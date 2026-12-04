/*
 * Guards the slide puzzle handshake of the device login: a gated login must
 * keep its request template and be acknowledged with an unknown type, the
 * puzzle ticket must round-trip through the persistent identity document, and
 * a newer ticket rotated by another connection must be retried silently.
 */

#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

#include "runtime/device_login.h"
#include "runtime/device_login_ticket_store.h"
#include "runtime/trusted_devices.h"

namespace {

int failures = 0;

void Check(bool condition, const char* what) {
  if (condition) return;
  std::cerr << "FAILED: " << what << "\n";
  ++failures;
}

constexpr MiniRtcSignalExchangeStage kPrepare = MiniRtcSignalExchangeStage::PrepareLogin;
constexpr MiniRtcSignalExchangeStage kIncoming = MiniRtcSignalExchangeStage::IncomingMessage;

const char* kDeviceId = "AB12CD34E";

std::string Exchange(crossdesk::DeviceLogin& login,
                     const crossdesk::TrustedDevices& identity,
                     MiniRtcSignalExchangeStage stage, const nlohmann::json& message) {
  std::array<char, 8192> response{};
  const int result = login.Exchange(stage, message, &identity, response.data(),
                                    response.size());
  if (result <= 0) return {};
  return std::string(response.data(), static_cast<size_t>(result));
}

nlohmann::json PrepareLoginMessage() {
  return nlohmann::json{{"type", "login"},
                        {"user_id", kDeviceId},
                        {"device_key", {{"version", 1}, {"public_key", "old"}}}};
}

nlohmann::json CaptchaRequired(const std::string& state) {
  return nlohmann::json{{"type", "login"},
                        {"status", "fail"},
                        {"reason", "captcha_required"},
                        {"error_code", "CAPTCHA_REQUIRED"},
                        {"captcha_ticket_state", state}};
}

nlohmann::json LoginChallenage() {
  return nlohmann::json{
      {"type", "login_challenge"},
      {"user_id", kDeviceId},
      {"device_key_version", 1},
      {"nonce", std::string(64, 'a')},
      {"password_required", false}};
}

nlohmann::json LoginSuccess(const std::string& ticket, std::int64_t expires_at) {
  nlohmann::json message{{"type", "login"},
                         {"status", "success"},
                         {"user_id", kDeviceId},
                         {"device_key_version", 1},
                         {"device_login_ticket_expires_at", expires_at}};
  if (!ticket.empty()) message["device_login_ticket"] = ticket;
  return message;
}

std::string ReadTicket(const crossdesk::DeviceLoginTicketStore& store) {
  return store.Get().token;
}

}  // namespace

int main() {
  using namespace crossdesk;
  const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();

  const auto directory =
      std::filesystem::current_path() / "build" / "device-login-captcha-test";
  std::error_code ignored;
  // Let TrustedDevices create the directory with the private ACL it requires.

  try {
    TrustedDevices identity(directory, directory / "cache");
    DeviceLoginTicketStore store(directory);

    // 1. A plain login carries no puzzle ticket and waits for the challenge.
    {
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      const auto login_json = Exchange(login, identity, kPrepare, PrepareLoginMessage());
      Check(!login_json.empty(), "prepare login");
      const auto parsed = nlohmann::json::parse(login_json, nullptr, false);
      Check(parsed.is_object(), "prepare login is json");
      Check(!parsed.contains("captcha_ticket"), "fresh login has no ticket");
    }

    // 2. The gated answer keeps the template and acknowledges the message with
    //    an unknown type instead of failing the transport.
    nlohmann::json gated_reply;
    {
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      const auto reply = Exchange(login, identity, kIncoming, CaptchaRequired("missing"));
      Check(!reply.empty(), "gated login acknowledged");
      gated_reply = nlohmann::json::parse(reply, nullptr, false);
      Check(gated_reply.is_object(), "gated reply is json");
      Check(gated_reply.value("type", "") == "captcha_pending", "gated reply type");
      Check(login.Captcha().required, "captcha is required");
      Check(!login.Pending(), "gated login is not pending");

      std::string retry;
      Check(login.PrepareCaptchaLogin(std::string(43, 'T'), &retry),
            "prepare puzzle retry");
      const auto retry_json = nlohmann::json::parse(retry, nullptr, false);
      Check(retry_json.is_object(), "retry is json");
      Check(retry_json.value("captcha_ticket", "") == std::string(43, 'T'),
            "retry carries the puzzle ticket");
      Check(!retry_json.contains("device_key") ||
                !retry_json["device_key"].contains("signature"),
            "retry asks for a fresh challenge");

      // The server answers a fresh login with a challenge; the signed reply
      // still carries the ticket that passed the puzzle.
      const auto challenge_reply =
          Exchange(login, identity, kIncoming, LoginChallenage());
      Check(!challenge_reply.empty(), "signed challenge reply");
      const auto signed_json = nlohmann::json::parse(challenge_reply, nullptr, false);
      Check(signed_json.is_object(), "signed reply is json");
      Check(signed_json.contains("device_key") &&
                signed_json["device_key"].contains("signature"),
            "signed reply has signature");
      Check(signed_json.value("captcha_ticket", "") == std::string(43, 'T'),
            "signed reply keeps the puzzle ticket");
    }

    // 3. The success answer stores the 90-day ticket and a later login sends it.
    {
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      Exchange(login, identity, kIncoming, LoginChallenage());
      const std::string ticket = std::string(43, 'A');
      Exchange(login, identity, kIncoming, LoginSuccess(ticket, now + 90 * 86400));
      Check(ReadTicket(store) == ticket, "ticket persisted");
      Check(store.Get().expires_at == now + 90 * 86400, "ticket expiry persisted");

      DeviceLogin next;
      next.SetInteractive(true);
      next.SetLoginTicketStore(&store);
      const auto login_json = Exchange(next, identity, kPrepare, PrepareLoginMessage());
      const auto parsed = nlohmann::json::parse(login_json, nullptr, false);
      Check(parsed.value("captcha_ticket", "") == ticket,
            "later login carries the ticket");
    }

    // 4. A device-ticket login only renews the expiry, it must not replace the
    //    ticket with an empty value.
    {
      DeviceLogin login;
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      Exchange(login, identity, kIncoming, LoginChallenage());
      Exchange(login, identity, kIncoming, LoginSuccess("", now + 120 * 86400));
      Check(ReadTicket(store) == std::string(43, 'A'), "renewal keeps the ticket");
      Check(store.Get().expires_at == now + 120 * 86400, "renewal extends the expiry");
    }

    // 5. A ticket the server no longer knows is cleared, so the next login does
    //    not keep sending a dead value.
    {
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      const auto reply = Exchange(login, identity, kIncoming, CaptchaRequired("expired"));
      Check(nlohmann::json::parse(reply, nullptr, false).value("type", "") ==
                "captcha_pending",
            "stale ticket still asks the user");
      Check(ReadTicket(store).empty(), "expired ticket cleared");
      Check(login.Captcha().required, "stale ticket requires the puzzle");
    }

    // 6. Another connection may rotate the ticket between our prepare and the
    //    gate answer: retry with the newer ticket instead of asking the user.
    {
      store.Set(std::string(43, 'B'), now + 90 * 86400);
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      std::string retry;
      Check(login.PrepareCaptchaLogin(std::string(43, 'C'), &retry),
            "prepare with a stale ticket");
      store.Set(std::string(43, 'D'), now + 90 * 86400);
      const auto reply = Exchange(login, identity, kIncoming, CaptchaRequired("expired"));
      Check(!reply.empty(), "rotation retry acknowledged");
      const auto parsed = nlohmann::json::parse(reply, nullptr, false);
      Check(parsed.value("type", "") == "login", "rotation retry is a login");
      Check(parsed.value("captcha_ticket", "") == std::string(43, 'D'),
            "rotation retry uses the newer ticket");
      Check(!login.Captcha().required, "rotation retry needs no puzzle");
      Check(ReadTicket(store) == std::string(43, 'D'), "rotated ticket kept");
    }

    // 7. A connection without a user interface fails instead of hanging.
    {
      store.Clear();
      DeviceLogin login;
      login.SetLoginTicketStore(&store);
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      std::array<char, 8192> response{};
      const int result = login.Exchange(kIncoming, CaptchaRequired("missing"),
                                        &identity, response.data(), response.size());
      Check(result == -1, "non-interactive login fails");
      Check(!login.Captcha().required, "non-interactive login hides the puzzle");
    }
  } catch (const std::exception& error) {
    std::cerr << "FAILED: exception: " << error.what() << "\n";
    return 1;
  }

  std::filesystem::remove_all(directory, ignored);
  if (failures != 0) {
    std::cerr << failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "device login captcha test passed\n";
  return 0;
}
