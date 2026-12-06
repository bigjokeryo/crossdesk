/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-02
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DEVICE_LOGIN_H_
#define _DEVICE_LOGIN_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

#include "minirtc.h"

namespace crossdesk {
class TrustedDevices;
class DeviceLoginTicketStore;

// One signaling connection's application authentication, owned by its callbacks.
class DeviceLogin {
 public:
  // The slide-puzzle gate state of the last login attempt. The signal thread
  // publishes it; the UI thread polls it to show or close the puzzle panel.
  struct CaptchaStatus {
    bool required = false;
    // The puzzle was solved and a login carrying the ticket is in flight.
    bool submitted = false;
    // Server-side state of the ticket we sent: missing/expired/invalid/...
    std::string ticket_state;
    int retry_after = 0;
  };

  // One address book entry delivered with a self-hosted server login reply or
  // a contacts_sync answer. relation is "member" (devices bound to the same
  // account) or "visited" (devices this account connected to).
  struct AccountContact {
    std::string device_id;
    std::string relation;
    bool online = false;
    std::int64_t last_connected_at = 0;
    std::string alias;
    std::string group;
  };

  int Exchange(MiniRtcSignalExchangeStage stage, const nlohmann::json& message,
               const TrustedDevices* identity, char* response, size_t capacity);
  bool Pending() const;
  bool UsedPassword() const { return used_password_; }

  CaptchaStatus Captcha() const;
  // Rebuild the login request with the ticket of a solved puzzle. The reply
  // carried by this request asks the server for a fresh challenge, which then
  // signs the ticket into the login. Returns false when there is nothing to
  // retry (no gated login, or the exchange already completed).
  bool PrepareCaptchaLogin(const std::string& ticket, std::string* login);
  // Abandon the puzzle gate: the pending login is dropped and the connection
  // has to be closed by the owner.
  void CancelCaptcha();

  // Shared, persistent device ticket store of this process. May be null when
  // the local identity is unavailable: the puzzle still works, it is just
  // never remembered.
  void SetLoginTicketStore(DeviceLoginTicketStore* store) { ticket_store_ = store; }
  // Only the GUI login drives the puzzle panel; session connections resume
  // silently from the store. Non-interactive logins fail when the puzzle is
  // required and no rotated ticket is available.
  void SetInteractive(bool interactive) { interactive_ = interactive; }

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
  // Address book of the self-hosted server account this login belongs to.
  // Updated by the login reply and by contacts_sync answers; the UI thread
  // polls a copy together with ContactsRevision() to apply it exactly once.
  std::vector<AccountContact> AccountContacts() const;
  std::uint64_t ContactsRevision() const;
  // Account username sent in the login JSON (empty for the public server).
  std::string AccountName() const;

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
  std::vector<AccountContact> account_contacts_;
  std::uint64_t contacts_revision_ = 0;
  // Caller holds account_mutex_. Replaces the address book and bumps the
  // revision even for an identical payload: the wall merge is idempotent.
  void ApplyContactsLocked(const nlohmann::json& contacts);
  Phase phase_ = Phase::Idle;
  bool used_password_ = false;

  // Guards request_/password_/phase_ against the UI thread (puzzle submit) and
  // the captcha fields against the UI thread (panel polling).
  mutable std::mutex state_mutex_;
  void ResetCaptchaLocked();
  bool BuildCaptchaLoginLocked(const std::string& ticket);
  int HandleCaptchaRequiredLocked(const nlohmann::json& message,
                                  char* response, size_t capacity);

  DeviceLoginTicketStore* ticket_store_ = nullptr;
  bool interactive_ = false;
  bool captcha_required_ = false;
  bool captcha_submitted_ = false;
  bool captcha_auto_retried_ = false;
  std::string captcha_ticket_state_;
  std::string captcha_ticket_sent_;
  int captcha_retry_after_ = 0;
};
}  // namespace crossdesk

#endif
