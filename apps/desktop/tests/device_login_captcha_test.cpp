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

#include "runtime/account_contacts_cache.h"
#include "runtime/address_book_naming.h"
#include "runtime/connection_auth_state.h"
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

    // 8. The login reply of a self-hosted account carries its address book, and
    //    the account name sent in the login JSON is exposed to the UI.
    {
      DeviceLogin login;
      login.SetInteractive(true);
      login.SetLoginTicketStore(&store);
      login.SetServerAccount("joker", "secret");
      Check(login.AccountName() == "joker", "account name from settings");
      Exchange(login, identity, kPrepare, PrepareLoginMessage());
      Exchange(login, identity, kIncoming, LoginChallenage());
      nlohmann::json success = LoginSuccess("", now + 86400);
      success["account_verified"] = true;
      success["account_devices"] = nlohmann::json::array({"AB12CD34E"});
      success["account_contacts"] = nlohmann::json::array(
          {{{"device_id", "111111111"}, {"relation", "member"},
            {"online", true}, {"last_connected_at", 1700000000},
            {"alias", "Office"}, {"group", "Work"}},
           {{"device_id", "222222222"}, {"relation", "visited"},
            {"online", false}, {"last_connected_at", 1700000100},
            {"alias", ""}, {"group", ""}}});
      Exchange(login, identity, kIncoming, success);
      const auto contacts = login.AccountContacts();
      Check(contacts.size() == 2, "login reply parsed two contacts");
      if (contacts.size() == 2) {
        Check(contacts[0].device_id == "111111111", "member device id");
        Check(contacts[0].relation == "member", "member relation");
        Check(contacts[0].online, "member online flag");
        Check(contacts[0].last_connected_at == 1700000000,
              "member last connected");
        Check(contacts[0].alias == "Office", "member alias");
        Check(contacts[0].group == "Work", "member group");
        Check(contacts[1].relation == "visited", "visited relation");
        Check(!contacts[1].online, "visited offline flag");
      }
      Check(login.ContactsRevision() != 0, "contacts revision bumped");

      // 9. contacts_sync keeps the address book fresh while the login is idle.
      const auto before = login.ContactsRevision();
      Exchange(login, identity, kIncoming,
               nlohmann::json{{"type", "contacts_sync"},
                              {"account_contacts", nlohmann::json::array(
                                   {{{"device_id", "333333333"},
                                     {"relation", "member"},
                                     {"online", false},
                                     {"last_connected_at", 1700000200},
                                     {"alias", "Lab"},
                                     {"group", ""}}})}});
      const auto synced = login.AccountContacts();
      Check(synced.size() == 1, "contacts_sync replaced the address book");
      Check(synced.size() == 1 && synced[0].alias == "Lab",
            "contacts_sync parsed the alias");
      Check(login.ContactsRevision() != before, "contacts_sync bumped revision");

      // 10. A malformed entry is skipped instead of poisoning the list.
      Exchange(login, identity, kIncoming,
               nlohmann::json{{"type", "contacts_sync"},
                              {"account_contacts", nlohmann::json::array(
                                   {{{"device_id", ""}, {"relation", "member"}},
                                    {{"device_id", "444444444"},
                                     {"relation", "visited"}}})}});
      Check(login.AccountContacts().size() == 1, "empty device id skipped");
    }

    // 11. The address book survives a restart through the cache file.
    {
      std::vector<DeviceLogin::AccountContact> saved;
      DeviceLogin::AccountContact member;
      member.device_id = "555555555";
      member.relation = "member";
      member.online = true;
      member.last_connected_at = 1700000300;
      member.alias = "Home";
      member.group = "Family";
      saved.push_back(member);
      AccountContactsCache cache(directory / "account-contacts.json");
      Check(cache.Save("lyst.example:4532", "joker", saved, {}), "cache saved");
      std::vector<DeviceLogin::AccountContact> loaded;
      std::string account, server;
      Check(cache.Load(&loaded, &account, &server), "cache loaded");
      Check(loaded.size() == 1, "cache kept one contact");
      Check(loaded.size() == 1 && loaded[0].alias == "Home", "cache alias");
      Check(account == "joker" && server == "lyst.example:4532",
            "cache remembers server and account");
      // 12. The one-shot "this device named itself" flag survives a restart,
      // so a name cleared by the user is not restored on every launch.
      cache.set_self_named(true);
      Check(cache.Save("lyst.example:4532", "joker", saved, {}),
            "cache saved with the naming flag");
      AccountContactsCache reloaded(directory / "account-contacts.json");
      std::vector<DeviceLogin::AccountContact> reloaded_contacts;
      Check(reloaded.Load(&reloaded_contacts, nullptr, nullptr),
            "cache reloaded");
      Check(reloaded.self_named(), "cache remembers the device was named");
      Check(!reloaded_contacts.empty() && reloaded_contacts[0].alias == "Home",
            "naming flag keeps the contacts");
    }
      // 12. The first login names this device after the computer name, unless
      // the server already holds a name or the user cleared it before.
      std::vector<DeviceLogin::AccountContact> book;
      DeviceLogin::AccountContact self;
      self.device_id = "555555555";
      self.relation = "member";
      book.push_back(self);
      Check(FirstLoginDeviceAlias(book, "555555555", "DESKTOP-ABC", false) ==
                "DESKTOP-ABC",
            "unnamed device takes the computer name");
      Check(FirstLoginDeviceAlias(book, "555555555", "DESKTOP-ABC", true).empty(),
            "an already named device is left alone");
      book[0].alias = "Office";
      Check(FirstLoginDeviceAlias(book, "555555555", "DESKTOP-ABC", false).empty(),
            "an existing alias is not overwritten");
      Check(FirstLoginDeviceAlias(book, "999999999", "DESKTOP-ABC", false).empty(),
            "a device outside the book is not named");
      book[0].alias.clear();
      Check(FirstLoginDeviceAlias(book, "555555555", " \t\n ", false).empty(),
            "a blank computer name is not sent");
      Check(SanitizeContactAlias("  Work \t PC \n") == "Work  PC",
            "alias drops control characters and outer spaces");
      Check(SanitizeContactAlias(std::string(40, 'a')).size() == 32,
            "alias is cut to the server limit");
      const std::string wide = "设备名称设备名称设备名称";
      Check(SanitizeContactAlias(wide) == wide.substr(0, 30),
            "alias cut keeps whole utf-8 characters");

      // 13. A same-account device joins without asking for a password: the
      // signal server authorizes it. Other targets still prompt up front.
      ConnectionAuthState member_auth;
      Check(member_auth.Begin("", true), "a passwordless join is attempted");
      auto snapshot = member_auth.Get();
      Check(!snapshot.password_required && snapshot.validating,
            "the password dialog stays closed while the join is attempted");
      ConnectionAuthState stranger_auth;
      Check(!stranger_auth.Begin(""), "an empty password does not join blindly");
      snapshot = stranger_auth.Get();
      Check(snapshot.password_required, "the password dialog opens for strangers");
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
