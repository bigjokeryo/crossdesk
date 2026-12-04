#include "runtime/device_login.h"

#include <algorithm>
#include <cstring>

#include "rd_log.h"
#include "runtime/trusted_devices.h"

namespace crossdesk {
int DeviceLogin::Exchange(MiniRtcSignalExchangeStage stage, const nlohmann::json& message,
    const TrustedDevices* identity, char* response, size_t capacity) {
  auto output = [&](const nlohmann::json& reply) {
    const auto text = reply.dump();
    if (text.empty() || text.size() > capacity) return -1;
    std::memcpy(response, text.data(), text.size());
    return static_cast<int>(text.size());
  };
  if (stage == MiniRtcSignalExchangeStage::PrepareLogin) {
    phase_ = Phase::Idle;
    used_password_ = false;
    password_.clear();
    request_ = message;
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
    LOG_INFO("Login request prepared: identity=ok account={} password={} bytes={}",
             server_account_.empty() ? "empty" : "set",
             server_account_password_.empty() ? "empty" : "set",
             static_cast<int>(request_.dump().size()));
    phase_ = Phase::AwaitingChallenge;
    return output(request_);
  }
  if (!Pending()) return 0;
  const auto type = message.value("type", "");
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
    password_.clear();
    return output(reply);
  }
  if (type == "login") {
    if (message.at("status") == "success") {
      if (phase_ != Phase::AwaitingResult || message.value("device_key_version", 0) != 1) return -1;
      const auto assigned = message.at("user_id").get<std::string>();
      const auto expected = request_.at("user_id").get<std::string>();
      if (assigned.empty() || (!expected.empty() && assigned != expected)) return -1;
      recovery_ = Recovery::Idle;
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
    }
    if (message.at("status") == "fail" &&
        message.value("error_code", "") == "AUTHENTICATION_FAILED" &&
        !request_.at("user_id").get_ref<const std::string&>().empty()) {
      auto expected = Recovery::Idle;
      recovery_.compare_exchange_strong(expected, Recovery::Rejected);
    }
    {
      std::lock_guard<std::mutex> lock(account_mutex_);
      if (message.value("status", "") != "success") {
        account_error_.clear();
        account_devices_.clear();
      }
    }
    password_.clear();
    request_.clear();
    phase_ = Phase::Idle;
  }
  return 0;
}

std::string DeviceLogin::AccountError() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return account_error_;
}

std::vector<std::string> DeviceLogin::AccountDevices() const {
  std::lock_guard<std::mutex> lock(account_mutex_);
  return account_devices_;
}
}  // namespace crossdesk
