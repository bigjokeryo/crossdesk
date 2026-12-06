#include "runtime/captcha_client.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#if !defined(CPPHTTPLIB_OPENSSL_SUPPORT)
#error \"The captcha endpoint is served over https: cpp-httplib must be built with OpenSSL support\"
#endif

#include <httplib.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>

#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#endif

#include "rd_log.h"
#include "stb_image.h"

namespace crossdesk::captcha_client {
namespace {

constexpr int kChallengeTimeoutSeconds = 5;
constexpr std::size_t kMaxEncodedImageBytes = 16u * 1024u * 1024u;

#ifdef _WIN32
// OpenSSL on Windows does not pick up the system trust anchors on its own, and
// a self-hosted server may present a public CA chain (Let's Encrypt) whose
// intermediate the client never saw before. Chain building is therefore
// delegated to the Windows certificate engine, the same one the browser uses
// for the very same server: it knows every trusted root, and the chain the
// server sent is offered as an additional store so no download is needed.
bool WindowsTrustsPeer(SSL* ssl) {
  if (!ssl) return false;
  X509* leaf = SSL_get1_peer_certificate(ssl);
  if (!leaf) return false;
  unsigned char* leaf_der = nullptr;
  const int leaf_length = i2d_X509(leaf, &leaf_der);
  X509_free(leaf);
  if (leaf_length <= 0) return false;
  PCCERT_CONTEXT leaf_context = CertCreateCertificateContext(
      X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, leaf_der,
      static_cast<DWORD>(leaf_length));
  OPENSSL_free(leaf_der);
  if (!leaf_context) return false;

  HCERTSTORE additional = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0,
                                        CERT_STORE_CREATE_NEW_FLAG, nullptr);
  STACK_OF(X509)* sent = SSL_get_peer_cert_chain(ssl);
  if (additional && sent) {
    for (int index = 0; index < sk_X509_num(sent); ++index) {
      unsigned char* der = nullptr;
      const int length = i2d_X509(sk_X509_value(sent, index), &der);
      if (length <= 0) continue;
      CertAddEncodedCertificateToStore(additional, X509_ASN_ENCODING, der,
                                       static_cast<DWORD>(length),
                                       CERT_STORE_ADD_NEW, nullptr);
      OPENSSL_free(der);
    }
  }

  CERT_CHAIN_PARA parameters{};
  parameters.cbSize = sizeof(parameters);
  PCCERT_CHAIN_CONTEXT chain = nullptr;
  const BOOL built = CertGetCertificateChain(
      nullptr, leaf_context, nullptr, additional, &parameters,
      CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, nullptr, &chain);
  bool trusted = false;
  if (built) {
    trusted = chain->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR;
    if (!trusted) {
      LOG_WARN("Captcha TLS chain was not trusted by Windows: status=0x{:x}",
               static_cast<unsigned>(chain->TrustStatus.dwErrorStatus));
    }
    CertFreeCertificateChain(chain);
  }
  CertFreeCertificateContext(leaf_context);
  if (additional) CertCloseStore(additional, 0);
  return trusted;
}

httplib::SSLVerifierResponse VerifyPeer(SSL* ssl) {
  return WindowsTrustsPeer(ssl)
             ? httplib::SSLVerifierResponse::CertificateAccepted
             : httplib::SSLVerifierResponse::CertificateRejected;
}
#endif

void ConfigureClient(httplib::Client& client) {
  client.set_connection_timeout(kChallengeTimeoutSeconds);
  client.set_read_timeout(kChallengeTimeoutSeconds);
  client.set_write_timeout(kChallengeTimeoutSeconds);
  client.set_max_timeout(15000);
  client.set_follow_location(false);
#ifdef _WIN32
  client.set_server_certificate_verifier(VerifyPeer);
#endif
}

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
std::string ExistingPath(const std::vector<std::string>& candidates) {
  for (const auto& candidate : candidates) {
    if (std::getenv(candidate.c_str()) != nullptr) return candidate;
    if (FILE* file = std::fopen(candidate.c_str(), "rb")) {
      std::fclose(file);
      return candidate;
    }
  }
  return {};
}

void ConfigureLinuxCaCerts(httplib::Client& client) {
  const auto file = ExistingPath({"/etc/ssl/certs/ca-certificates.crt",
                                  "/etc/pki/tls/certs/ca-bundle.crt",
                                  "/etc/ssl/cert.pem",
                                  "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem"});
  const auto directory = ExistingPath({"/etc/ssl/certs", "/etc/pki/tls/certs"});
  if (file.empty() && directory.empty()) return;
  client.set_ca_cert_path(file, directory);
}
#endif

int RetryAfterSeconds(const httplib::Response& response) {
  const auto value = response.get_header_value("Retry-After");
  if (value.empty()) return 0;
  try {
    return std::max(0, std::stoi(value));
  } catch (... ) {
    return 0;
  }
}

std::string ServerError(const nlohmann::json& body, const char* fallback) {
  if (body.is_object() && body.contains("error") && body["error"].is_string()) {
    return body["error"].get<std::string>();
  }
  return fallback;
}

}  // namespace

std::vector<std::uint8_t> DecodeBase64(const std::string& text) {
  auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
  };
  std::vector<std::uint8_t> decoded;
  decoded.reserve(text.size() / 4 * 3 + 3);
  int buffer = 0;
  int bits = 0;
  for (const char c : text) {
    if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
    const int digit = value(c);
    if (digit < 0) continue;
    buffer = (buffer << 6) | digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      decoded.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xff));
    }
  }
  return decoded;
}

bool DecodeImage(const std::vector<std::uint8_t>& encoded,
                 std::vector<std::uint8_t>* rgba, int* width, int* height) {
  if (!rgba || !width || !height || encoded.empty() ||
      encoded.size() > kMaxEncodedImageBytes) return false;
  int image_width = 0;
  int image_height = 0;
  int channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()),
                                          &image_width, &image_height, &channels, 4);
  if (!pixels) return false;
  if (image_width <= 0 || image_height <= 0) {
    stbi_image_free(pixels);
    return false;
  }
  const auto bytes = static_cast<std::size_t>(image_width) *
                     static_cast<std::size_t>(image_height) * 4u;
  rgba->assign(pixels, pixels + bytes);
  stbi_image_free(pixels);
  *width = image_width;
  *height = image_height;
  return true;
}

ChallengeResult FetchChallenge(const std::string& base_url) {
  ChallengeResult result;
  if (base_url.empty()) {
    result.error = "missing_server_url";
    return result;
  }
  httplib::Client client(base_url);
  ConfigureClient(client);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigureLinuxCaCerts(client);
#endif
  auto response = client.Get("/api/captcha/challenge");
  if (!response) {
    result.error = httplib::to_string(response.error());
    LOG_WARN("Captcha challenge request failed: {} ({})", result.error, base_url);
    return result;
  }
  const auto body = nlohmann::json::parse(response->body, nullptr, false);
  result.retry_after = RetryAfterSeconds(*response);
  if (response->status == 503) {
    result.status = ChallengeResult::Status::disabled;
    result.error = ServerError(body, "captcha_disabled");
    return result;
  }
  if (response->status != 200 || !body.is_object()) {
    result.error = response->status == 200
        ? std::string("invalid_challenge_response")
        : "http_" + std::to_string(response->status);
    LOG_WARN("Captcha challenge rejected: status={} error={}", response->status,
             ServerError(body, result.error.c_str()));
    return result;
  }
  auto& challenge = result.challenge;
  challenge.challenge_id = body.value("challenge_id", std::string{});
  if (challenge.challenge_id.empty()) {
    result.error = "missing_challenge_id";
    return result;
  }
  challenge.display_x = body.value("display_x", 0);
  challenge.display_y = body.value("display_y", 0);
  challenge.tile_width = body.value("tile_width", 0);
  challenge.tile_height = body.value("tile_height", 0);
  challenge.ttl_seconds = body.value("ttl_seconds", 0);
  const auto master = DecodeBase64(body.value("master_image", std::string{}));
  const auto tile = DecodeBase64(body.value("tile_image", std::string{}));
  int master_width = 0;
  int master_height = 0;
  int tile_width = 0;
  int tile_height = 0;
  if (!DecodeImage(master, &challenge.master_rgba, &master_width, &master_height) ||
      !DecodeImage(tile, &challenge.tile_rgba, &tile_width, &tile_height)) {
    result.error = "image_decode_failed";
    return result;
  }
  challenge.image_width = master_width;
  challenge.image_height = master_height;
  if (challenge.tile_width <= 0) challenge.tile_width = tile_width;
  if (challenge.tile_height <= 0) challenge.tile_height = tile_height;
  challenge.display_x = std::clamp(challenge.display_x, 0,
                                   std::max(0, master_width - challenge.tile_width));
  challenge.display_y = std::clamp(challenge.display_y, 0,
                                   std::max(0, master_height - challenge.tile_height));
  result.status = ChallengeResult::Status::ok;
  LOG_INFO("Captcha challenge loaded: image={}x{} tile={}x{} display=({},{}) ttl={}s",
           challenge.image_width, challenge.image_height, challenge.tile_width,
           challenge.tile_height, challenge.display_x, challenge.display_y,
           challenge.ttl_seconds);
  return result;
}

VerifyResult VerifyAnswer(const std::string& base_url, const std::string& challenge_id,
                          int tile_x, int tile_y) {
  VerifyResult result;
  if (base_url.empty() || challenge_id.empty()) {
    result.error = "missing_challenge";
    return result;
  }
  httplib::Client client(base_url);
  ConfigureClient(client);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigureLinuxCaCerts(client);
#endif
  const nlohmann::json request = {
      {"challenge_id", challenge_id},
      {"value", std::to_string(tile_x) + "," + std::to_string(tile_y)}};
  auto response = client.Post("/api/captcha/verify", request.dump(), "application/json");
  if (!response) {
    result.error = httplib::to_string(response.error());
    LOG_WARN("Captcha verify request failed: {}", result.error);
    return result;
  }
  const auto body = nlohmann::json::parse(response->body, nullptr, false);
  result.error_code = ServerError(body, "");
  result.retry_after = RetryAfterSeconds(*response);
  switch (response->status) {
    case 200:
      if (body.is_object() && body.contains("ticket") && body["ticket"].is_string()) {
        result.ticket = body["ticket"].get<std::string>();
        result.expires_in = body.value("expires_in", 0);
        result.status = VerifyResult::Status::ok;
      } else {
        result.error = "missing_ticket";
      }
      break;
    case 400:
      result.status = result.error_code == "challenge_mismatch"
          ? VerifyResult::Status::mismatch : VerifyResult::Status::expired;
      result.error = result.error_code.empty() ? "challenge_rejected" : result.error_code;
      break;
    case 503:
      result.status = VerifyResult::Status::busy;
      result.error = result.error_code.empty() ? "captcha_unavailable" : result.error_code;
      break;
    default:
      result.error = "http_" + std::to_string(response->status);
      break;
  }
  if (result.status == VerifyResult::Status::ok) {
    LOG_INFO("Captcha solved: ticket acquired (expires_in={}s)", result.expires_in);
  } else {
    LOG_WARN("Captcha verify rejected: status={} code={} error={}",
             static_cast<int>(result.status), result.error_code, result.error);
  }
  return result;
}
}  // namespace crossdesk::captcha_client
