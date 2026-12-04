/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-05
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "runtime/server_trust.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <memory>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>

#include "platform/windows/executable_path.h"
#else
#include <unistd.h>
#endif

namespace crossdesk {
namespace {

std::string OpenSslError() {
  const unsigned long code = ERR_get_error();
  if (code == 0) return {};
  char buffer[256] = {};
  ERR_error_string_n(code, buffer, sizeof(buffer));
  return buffer;
}

std::string NameToString(X509_NAME* name) {
  if (name == nullptr) return {};
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), &BIO_free);
  if (!bio) return {};
  X509_NAME_print_ex(bio.get(), name, 0, XN_FLAG_ONELINE);
  char* data = nullptr;
  const long length = BIO_get_mem_data(bio.get(), &data);
  if (data == nullptr || length <= 0) return {};
  return std::string(data, static_cast<size_t>(length));
}

std::string DigestToString(const unsigned char* digest, unsigned int length) {
  static const char* kHex = "0123456789ABCDEF";
  std::string text;
  text.reserve(length * 3);
  for (unsigned int i = 0; i < length; ++i) {
    if (i != 0) text.push_back(':');
    text.push_back(kHex[digest[i] >> 4]);
    text.push_back(kHex[digest[i] & 0x0F]);
  }
  return text;
}

#ifdef _WIN32
std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return {};
  const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  if (length <= 0) return {};
  std::wstring wide(static_cast<size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), length) <= 0)
    return {};
  wide.pop_back();
  return wide;
}

bool IsRootTrustedInScope(const std::vector<std::uint8_t>& der, DWORD scope) {
  if (der.empty()) return false;
  HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                   scope | CERT_STORE_READONLY_FLAG, L"Root");
  if (store == nullptr) return false;
  bool found = false;
  PCCERT_CONTEXT wanted = CertCreateCertificateContext(
      X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, der.data(),
      static_cast<DWORD>(der.size()));
  if (wanted != nullptr) {
    PCCERT_CONTEXT existing = CertFindCertificateInStore(
        store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_EXISTING,
        wanted, nullptr);
    found = existing != nullptr;
    if (existing != nullptr) CertFreeCertificateContext(existing);
    CertFreeCertificateContext(wanted);
  }
  CertCloseStore(store, 0);
  return found;
}
#endif

}  // namespace

ServerTrustResult FetchServerTrust(const std::string& host, int port) {
  ServerTrustResult result;
  result.info.endpoint = host + ":" + std::to_string(port);
  if (host.empty() || port <= 0 || port > 65535) {
    result.error = "invalid server endpoint";
    return result;
  }

  ERR_clear_error();
  std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(
      SSL_CTX_new(TLS_client_method()), &SSL_CTX_free);
  if (!context) {
    result.error = "cannot create the TLS context: " + OpenSslError();
    return result;
  }
  SSL_CTX_set_verify(context.get(), SSL_VERIFY_NONE, nullptr);

  std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()),
                                                &SSL_free);
  if (!ssl) {
    result.error = "cannot create the TLS session: " + OpenSslError();
    return result;
  }
  // Ownership of the socket moves to the TLS session.
  const std::string target = host + ":" + std::to_string(port);
  BIO* connection = BIO_new_connect(target.c_str());
  if (connection == nullptr) {
    result.error = "cannot allocate the network socket";
    return result;
  }
  SSL_set_bio(ssl.get(), connection, connection);
  SSL_set_connect_state(ssl.get());
  SSL_set_tlsext_host_name(ssl.get(), host.c_str());
  if (SSL_connect(ssl.get()) != 1) {
    result.error = "TLS handshake failed: " + OpenSslError();
    return result;
  }

  STACK_OF(X509)* chain = SSL_get_peer_cert_chain(ssl.get());
  if (chain == nullptr || sk_X509_num(chain) == 0) {
    result.error = "the server did not present a certificate chain";
    return result;
  }
  // Self-hosted appliances append their root to the chain so a client can
  // learn the trust anchor without a second connection.
  X509* root = sk_X509_value(chain, sk_X509_num(chain) - 1);
  if (root == nullptr) {
    result.error = "the server certificate chain is unreadable";
    return result;
  }
  if (X509_check_issued(root, root) != X509_V_OK) {
    // The chain stops at an intermediate: the trust anchor is a CA that ships
    // with the operating system (ACME, commercial CAs), so there is nothing to
    // install for the SYSTEM host. Name the last element for the settings log.
    result.info.public_chain = true;
    result.info.subject = NameToString(X509_get_subject_name(root));
    result.info.issuer = NameToString(X509_get_issuer_name(root));
    result.ok = true;
    return result;
  }

  unsigned char* der = nullptr;
  const int der_length = i2d_X509(root, &der);
  if (der == nullptr || der_length <= 0) {
    result.error = "cannot serialize the server root certificate";
    return result;
  }
  result.info.root_der.assign(der, der + der_length);
  OPENSSL_free(der);

  result.info.subject = NameToString(X509_get_subject_name(root));
  result.info.issuer = NameToString(X509_get_issuer_name(root));
  unsigned char digest[EVP_MAX_MD_SIZE] = {};
  unsigned int digest_length = 0;
  if (X509_digest(root, EVP_sha256(), digest, &digest_length) == 1)
    result.info.fingerprint_sha256 = DigestToString(digest, digest_length);

  result.ok = true;
  return result;
}

bool IsRootTrustedByMachine(const std::vector<std::uint8_t>& der) {
#ifdef _WIN32
  return IsRootTrustedInScope(der, CERT_SYSTEM_STORE_LOCAL_MACHINE);
#else
  (void)der;
  return false;
#endif
}

bool IsRootTrustedByUser(const std::vector<std::uint8_t>& der) {
#ifdef _WIN32
  return IsRootTrustedInScope(der, CERT_SYSTEM_STORE_CURRENT_USER);
#else
  (void)der;
  return false;
#endif
}

bool InstallRootForMachine(const std::vector<std::uint8_t>& der,
                           std::string* error) {
#ifdef _WIN32
  if (der.empty()) {
    if (error) *error = "the server root certificate is empty";
    return false;
  }
  if (!IsProcessElevated()) {
    if (error) *error = "administrator rights are required";
    return false;
  }
  HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                   CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");
  if (store == nullptr) {
    if (error)
      *error = "cannot open the machine root store (Win32 " +
               std::to_string(GetLastError()) + ")";
    return false;
  }
  const BOOL added = CertAddEncodedCertificateToStore(
      store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, der.data(),
      static_cast<DWORD>(der.size()), CERT_STORE_ADD_USE_EXISTING, nullptr);
  const DWORD last_error = added ? ERROR_SUCCESS : GetLastError();
  CertCloseStore(store, 0);
  if (!added) {
    if (error)
      *error = "cannot install the server root certificate (Win32 " +
               std::to_string(last_error) + ")";
    return false;
  }
  return true;
#else
  (void)der;
  if (error) *error = "installing a root certificate is only supported on Windows";
  return false;
#endif
}

bool IsProcessElevated() {
#ifdef _WIN32
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  TOKEN_ELEVATION elevation{};
  DWORD size = sizeof(elevation);
  const bool elevated =
      GetTokenInformation(token, TokenElevation, &elevation, size, &size) &&
      elevation.TokenIsElevated != 0;
  CloseHandle(token);
  return elevated;
#else
  return geteuid() == 0;
#endif
}

bool RelaunchElevated(const std::string& arguments, std::string* error) {
#ifdef _WIN32
  const std::wstring executable = platform::CurrentExecutablePath();
  const std::wstring parameters = Utf8ToWide(arguments);
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"runas";
  info.lpFile = executable.c_str();
  info.lpParameters = parameters.c_str();
  info.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&info)) {
    if (error)
      *error = "the elevation request failed (Win32 " +
               std::to_string(GetLastError()) + ")";
    return false;
  }
  if (info.hProcess != nullptr) CloseHandle(info.hProcess);
  return true;
#else
  (void)arguments;
  if (error) *error = "elevation is only supported on Windows";
  return false;
#endif
}

}  // namespace crossdesk
