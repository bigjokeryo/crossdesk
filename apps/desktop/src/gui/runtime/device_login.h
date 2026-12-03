/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-02
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DEVICE_LOGIN_H_
#define _DEVICE_LOGIN_H_

#include <atomic>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "minirtc.h"

namespace crossdesk {
class TrustedDevices;

// One signaling connection's application authentication, owned by its callbacks.
class DeviceLogin {
 public:
  int Exchange(MiniRtcSignalExchangeStage stage, const nlohmann::json& message,
               const TrustedDevices* identity, char* response, size_t capacity);
  bool Pending() const { return phase_ != Phase::Idle; }
  bool UsedPassword() const { return used_password_; }

  // Server account credentials for custom/self-hosted signaling servers.
  // Empty username means public server: no account fields in the login JSON.
  // The password may be empty: the server then verifies the account binding
  // recorded from a previous login (or asks the user for the password).
  void SetServerAccount(std::string username, std::string password) {
    server_account_ = std::move(username);
    server_account_password_ = std::move(password);
  }
  const std::string& server_account() const { return server_account_; }

  // Server account verification result of the last login. Exchange runs on
  // the signal thread; the UI thread reads these copies under a lock.
  // A non-empty error means the device authenticated but the server account
  // check failed (the device is therefore offline/permission-limited).
  std::string AccountError() const;
  std::vector<std::string> AccountDevices() const;

  bool IdentityRejected() const { return recovery_ == Recovery::Rejected; }
  bool RequestRegistration() {
    auto expected = Recovery::Rejected;
    return recovery_.compare_exchange_strong(expected, Recovery::RegisterOnce);
  }
  void CancelRegistration() {
    auto expected = Recovery::RegisterOnce;
    recovery_.compare_exchange_strong(expected, Recovery::Rejected);
  }

 private:
  enum class Recovery { Idle, Rejected, RegisterOnce };
  std::atomic<Recovery> recovery_{Recovery::Idle};
  enum class Phase { Idle, AwaitingChallenge, AwaitingResult };
  nlohmann::json request_;
  std::string password_;
  std::string server_account_;
  std::string server_account_password_;
  mutable std::mutex account_mutex_;
  std::string account_error_;
  std::vector<std::string> account_devices_;
  Phase phase_ = Phase::Idle;
  bool used_password_ = false;
};
}  // namespace crossdesk

#endif
