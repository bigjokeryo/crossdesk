#include "runtime/device_login.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "rd_log.h"
#include "runtime/device_login_ticket_store.h"
#include "runtime/trusted_devices.h"

namespace crossdesk {
namespace {

// Acknowledge a login the server gated behind the puzzle. The message is
// deliberately of an unknown type: the server only logs it and keeps the
// connection open, while miniRTC treats it as consumed instead of failing the
// whole login (which would drop the connection before the puzzle is solved).
constexpr const char* kCaptchaPendingType = "captcha_pending";

int WriteReply(const nlohmann::json& reply, char* response, size_t capacity) {
  const auto text = reply.dump();
  if (text.empty() || text.size() > capacity) return -1;
  std::memcpy(response, text.data(), text.size());
  return static_cast<int>(text.size());
}

}  // namespace

int DeviceLogin::Exchange(MiniRtcSignalExchangeStage stage, const nlohmann::json& message,
    const TrustedDevices* identity, char* response, size_t capacity) {
  auto output = [&](const nlohmann::json& reply) {
    return WriteReply(reply, response, capacity);
  };
  std::lock_guard<std::mutex> lock(state_mutex_);
  if (stage == MiniRtcSignalExchangeStage::PrepareLogin) {
    phase_ = Phase::Idle;
    used_password_ = false;
    password_.clear();
    request_ = message;
    ResetCaptchaLocked();
    if (!identity) {
      LOG_ERROR("Device login: local identity is unavailable, refusing to send a login without it");
      return -1;
    }  // Never fall back when local key storage fails.
    auto expected = Recovery::RegisterOnce;
    const auto login = recovery_.compare_exchange_strong(expected, Recovery::Idle)
        ? std::string{} : message.at("user_id").get<std::string>();
    const auto at = login.find('@');
    request_["user_id"] = login.substr(0, at);
    if (at != std::string::npos) password_ = login.substr(at + 1);
    request_["device_key"] = {{"version", 1}, {"public_key", identity->PublicKey()}};
    request_.erase("reconnect_token");
    request_.erase("reconnect_version");
    // Self-hosted server account: "account" is always present for a custom
    // server (the server binds the device to it after verifying the password
    // once), "account_password" only when a password is supplied.
    if (!server_account_.empty()) {
      request_["account"] = server_account_;
      if (!server_account_password_.empty()) {
        request_["account_password"] = server_account_password_;
      } else {
        request_.erase("account_password");
      }
    }
    // The long-lived device ticket skips the puzzle until it expires. The
    // server is authoritative: a stale value is rejected there and cleared.
    if (ticket_store_) {
      const auto ticket = ticket_store_->Get();
      if (ticket.valid()) {
        request_["captcha_ticket"] = ticket.token;
        captcha_ticket_sent_ = ticket.token;
      }
    }
    LOG_INFO("Login request prepared: identity=ok account={} password={} ticket={} bytes={}",
             server_account_.empty() ? "empty" : "set",
             server_account_password_.empty() ? "empty" : "set",
             captcha_ticket_sent_.empty() ? "empty" : "set",
             static_cast<int>(request_.dump().size()));
    phase_ = Phase::AwaitingChallenge;
    return output(request_);
  }
  // A contacts_sync answer can arrive at any time after the login completed:
  // it is not part of the login state machine, so it is handled before the
  // pending-login guard.
  const auto type = message.value("type", "");
  if (type == "contacts_sync") {
    if (message.contains("account_contacts") &&
        message["account_contacts"].is_array()) {
      std::lock_guard<std::mutex> lock(account_mutex_);
      ApplyContactsLocked(message["account_contacts"]);
      LOG_INFO("Account contacts synchronized: {} entries",
               static_cast<int>(account_contacts_.size()));
    }
    return 0;
  }
  if (phase_ == Phase::Idle) return 0;
  if (type == "login_challenge") {
    if (!identity || phase_ != Phase::AwaitingChallenge || message.at("device_key_version") != 1 ||
        message.at("user_id") != request_.at("user_id")) return -1;
    const auto nonce = message.at("nonce").get<std::string>();
    if (nonce.size() != 64 || !std::all_of(nonce.begin(), nonce.end(),
        [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
      return -1;
    const auto id = request_.at("user_id").get<std::string>();
    auto reply = request_;
    used_password_ = message.at("password_required").get<bool>();
    if (used_password_) {
      if (id.empty() || id.rfind("C-", 0) == 0 || password_.empty()) return -1;
      reply["user_id"] = id + "@" + password_;
    }
    const auto transcript = nlohmann::json::array(
        {"crossdesk.device-login.v1", id, identity->PublicKey(), nonce}).dump();
    reply["device_key"]["nonce"] = nonce;
    reply["device_key"]["signature"] = identity->Sign(transcript);
    phase_ = Phase::AwaitingResult;
    return output(reply);
  }
  if (type == "login") {
    const auto status = message.value("status", "");
    if (status == "fail" && message.value("error_code", "") == "CAPTCHA_REQUIRED") {
      return HandleCaptchaRequiredLocked(message, response, capacity);
    }
    if (status == "success") {
      if (phase_ != Phase::AwaitingResult || message.value("device_key_version", 0) != 1) return -1;
      const auto assigned = message.at("user_id").get<std::string>();
      const auto expected = request_.at("user_id").get<std::string>();
      if (assigned.empty() || (!expected.empty() && assigned != expected)) return -1;
      recovery_ = Recovery::Idle;
      if (ticket_store_) {
        const auto token = message.value("device_login_ticket", std::string{});
        const auto expires_at = message.value("device_login_ticket_expires_at", std::int64_t{0});
        if (!token.empty() && expires_at > 0) {
          ticket_store_->Set(token, expires_at);
        } else if (expires_at > 0) {
          // A device-ticket login only renews the expiry of the same ticket.
          ticket_store_->Touch(expires_at);
        }
      }
      // Self-hosted server account verification (sent only when the server
      // has accounts enabled). A failed account check leaves this device
      // authenticated but offline/permission-limited on that server.
      if (message.value("account_verified", true) &&
          !message.contains("account_error") && message.contains("account_devices") &&
          message["account_devices"].is_array()) {
        std::lock_guard<std::mutex> lock(account_mutex_);
        account_error_.clear();
        account_devices_.clear();
        for (const auto& device : message["account_devices"]) {
          if (device.is_string()) account_devices_.push_back(device.get<std::string>());
        }
      } else if (message.value("account_verified", true)) {
        std::lock_guard<std::mutex> lock(account_mutex_);
        account_error_.clear();
        account_devices_.clear();
      } else if (message.contains("account_error") && message["account_error"].is_string()) {
        std::lock_guard<std::mutex> lock(account_mutex_);
        account_error_ = message["account_error"].get<std::string>();
        account_devices_.clear();
        LOG_WARN("Signal account gate rejected this device: {} (set the account and password in the self-hosted settings and restart)",
                 account_error_);
      }
      // The address book replaces the legacy account_devices list as the
      // source of the wall's devices. A server without accounts omits it.
      if (message.contains("account_contacts") &&
          message["account_contacts"].is_array()) {
        std::lock_guard<std::mutex> lock(account_mutex_);
        ApplyContactsLocked(message["account_contacts"]);
        LOG_INFO("Login reply carried {} account contacts",
                 static_cast<int>(account_contacts_.size()));
      }
    }
    if (status == "fail" &&
        message.value("error_code", "") == "AUTHENTICATION_FAILED" &&
        !request_.at("user_id").get_ref<const std::string&>().empty()) {
      auto expected = Recovery::Idle;
      recovery_.compare_exchange_strong(expected, Recovery::Rejected);
    }
    {
      std::lock_guard<std::mutex> lock(account_mutex_);
      if (status != "success") {
        account_error_.clear();
        account_devices_.clear();
      }
    }
    password_.clear();
    request_.clear();
    phase_ = Phase::Idle;
    ResetCaptchaLocked();
  }
  return 0;
}

bool DeviceLogin::Pending() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return phase_ != Phase::Idle;
}

DeviceLogin::CaptchaStatus DeviceLogin::Captcha() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  CaptchaStatus status;
  status.required = captcha_required_;
  status.submitted = captcha_submitted_;
  status.ticket_state = captcha_ticket_state_;
  status.retry_after = captcha_retry_after_;
  return status;
}

bool DeviceLogin::PrepareCaptchaLogin(const std::string& ticket, std::string* login) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  if (!login || !BuildCaptchaLoginLocked(ticket)) return false;
  *login = request_.dump();
  return true;
}

void DeviceLogin::CancelCaptcha() {
  std::lock_guard<std::mutex> lock(state_mutex_);
  ResetCaptchaLocked();
  phase_ = Phase::Idle;
  request_.clear();
  password_.clear();
}

bool DeviceLogin::BuildCaptchaLoginLocked(const std::string& ticket) {
  if (!request_.is_object() || request_.empty()) return false;
  if (ticket.empty()) {
    request_.erase("captcha_ticket");
  } else {
    request_["captcha_ticket"] = ticket;
  }
  captcha_ticket_sent_ = ticket;
  captcha_submitted_ = true;
  phase_ = Phase::AwaitingChallenge;
  return true;
}

int DeviceLogin::HandleCaptchaRequiredLocked(const nlohmann::json& message,
                                             char* response, size_t capacity) {
  const auto state = message.value("captcha_ticket_state", std::string{});
  const auto retry_after = message.value("retry_after", 0);
  const std::string sent = captcha_ticket_sent_;
  const auto stored = ticket_store_ ? ticket_store_->Get()
                                    : DeviceLoginTicketStore::Ticket{};
  // Another connection of this device may have rotated the ticket after this
  // login was sent (the server keeps one ticket per device). Prefer the newer
  // ticket over asking the user to solve the puzzle again.
  if (!captcha_auto_retried_ && !stored.token.empty() && stored.token != sent) {
    if (BuildCaptchaLoginLocked(stored.token)) {
      captcha_auto_retried_ = true;
      captcha_required_ = false;
      captcha_submitted_ = false;
      LOG_INFO("Device login gated by the puzzle: retrying with the ticket of another connection");
      return WriteReply(request_, response, capacity);
    }
  }
  // The server refused the ticket we presented: whatever state it named, the
  // stored credential is no longer valid for this login, so drop it and let
  // the puzzle re-issue a fresh one. Keeping an unrecognized state stored
  // would make every future login fail the same way until the ticket expired.
  if (ticket_store_ && ticket_store_->Matches(sent)) ticket_store_->Clear();
  captcha_ticket_state_ = state;
  captcha_retry_after_ = retry_after;
  captcha_submitted_ = false;
  if (!interactive_) {
    LOG_WARN("Device login requires the slide puzzle (state={}) on a connection with no user interface",
             state);
    captcha_required_ = false;
    return -1;
  }
  // Keep request_ and password_: the retry has to ask for a fresh challenge
  // and sign it with the same identity (and password for legacy devices).
  captcha_required_ = true;
  phase_ = Phase::Idle;
  LOG_INFO("Device login requires the slide puzzle (ticket_state={}, retry_after={})",
           state, retry_after);
  return WriteReply(nlohmann::json{{"type", kCaptchaPendingType}}, response, capacity);
}

void DeviceLogin::ResetCaptchaLocked() {
  captcha_required_ = false;
  captcha_submitted_ = false;
  captcha_auto_retried_ = false;
  captcha_ticket_state_.clear();
  captcha_ticket_sent_.clear();
  captcha_retry_after_ = 0;
}

std::string DeviceLogin::AccountError() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return account_error_;
}

std::vector<std::string> DeviceLogin::AccountDevices() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return account_devices_;
}

std::vector<DeviceLogin::AccountContact> DeviceLogin::AccountContacts() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return account_contacts_;
}

std::uint64_t DeviceLogin::ContactsRevision() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return contacts_revision_;
}

std::string DeviceLogin::AccountName() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return server_account_;
}

void DeviceLogin::ApplyContactsLocked(const nlohmann::json& contacts) {
  std::vector<AccountContact> parsed;
  for (const auto& entry : contacts) {
    if (!entry.is_object()) continue;
    AccountContact contact;
    contact.device_id = entry.value("device_id", std::string{});
    if (contact.device_id.empty() || contact.device_id.size() > 128 ||
        contact.device_id.find('\0') != std::string::npos)
      continue;
    contact.relation = entry.value("relation", std::string{});
    contact.online = entry.value("online", false);
    contact.last_connected_at =
        entry.value("last_connected_at", std::int64_t{0});
    contact.alias = entry.value("alias", std::string{});
    contact.group = entry.value("group", std::string{});
    parsed.push_back(std::move(contact));
  }
  // A periodic contacts_sync round trip returns the same list most of the
  // time. Bumping the revision unconditionally would make the wall re-apply,
  // rewrite the cache file and rename this device on every poll, so treat an
  // identical payload as a no-op. last_connected_at is excluded on purpose:
  // the server refreshes it for the caller's own row on every sync, so it
  // would otherwise keep the list perpetually "changed".
  if (account_contacts_.size() == parsed.size() &&
      std::equal(parsed.begin(), parsed.end(), account_contacts_.begin(),
                 [](const AccountContact& a, const AccountContact& b) {
                   return a.device_id == b.device_id &&
                          a.relation == b.relation && a.online == b.online &&
                          a.alias == b.alias && a.group == b.group;
                 })) {
    return;
  }
  account_contacts_ = std::move(parsed);
  ++contacts_revision_;
}
}  // namespace crossdesk
