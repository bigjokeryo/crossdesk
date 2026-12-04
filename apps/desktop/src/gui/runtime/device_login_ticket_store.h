/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DEVICE_LOGIN_TICKET_STORE_H_
#define _DEVICE_LOGIN_TICKET_STORE_H_

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

namespace crossdesk {

// The server-issued device login ticket lets this device skip the slide
// puzzle until it expires. It is written into the persistent identity
// document so it survives restarts, and the in-memory copy is shared by every
// signaling connection of this process (the server rotates the ticket on a
// puzzle login, so all connections must observe the same value).
class DeviceLoginTicketStore {
 public:
  struct Ticket {
    std::string token;
    std::int64_t expires_at = 0;

    bool valid() const { return !token.empty(); }
  };

  explicit DeviceLoginTicketStore(std::filesystem::path directory);

  Ticket Get() const;
  bool Matches(const std::string& token) const;
  // A new ticket issued after a puzzle login.
  void Set(const std::string& token, std::int64_t expires_at);
  // Sliding expiry of the ticket this device just used.
  void Touch(std::int64_t expires_at);
  void Clear();

 private:
  void PersistLocked();

  const std::filesystem::path directory_;
  mutable std::mutex mutex_;
  Ticket ticket_;
};
}  // namespace crossdesk

#endif
