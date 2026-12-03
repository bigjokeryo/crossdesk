/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-02
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DEVICE_LOGIN_H_
#define _DEVICE_LOGIN_H_

#include <atomic>
#include <nlohmann/json.hpp>
#include <string>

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

  // Optional authorization code sent to custom/self-hosted signaling servers.
  // Empty means public server: the field is omitted entirely from login JSON.
  void SetServerAuthCode(std::string code) { server_auth_code_ = std::move(code); }
  const std::string& server_auth_code() const { return server_auth_code_; }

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
  std::string server_auth_code_;
  Phase phase_ = Phase::Idle;
  bool used_password_ = false;
};
}  // namespace crossdesk

#endif
