/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-06
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _ACCOUNT_CONTACTS_CACHE_H_
#define _ACCOUNT_CONTACTS_CACHE_H_

#include <filesystem>
#include <string>
#include <vector>

#include "runtime/device_login.h"

namespace crossdesk {

// Last address book delivered by a self-hosted server for one server/account.
// The UI reads it at startup so the wall shows the account devices before the
// signaling login completes, and rewrites it after every login reply.
class AccountContactsCache {
 public:
  explicit AccountContactsCache(std::filesystem::path path);

  // Returns false when the file is missing or was written for another
  // server/account than the caller expects. Groups keeps the empty groups the
  // user created for this account: the server only stores a group on a device,
  // so a group without devices would otherwise disappear on the next sync.
  bool Load(std::vector<DeviceLogin::AccountContact>* contacts,
            std::string* account, std::string* server,
            std::vector<std::string>* groups = nullptr) const;
  bool Save(const std::string& server, const std::string& account,
            const std::vector<DeviceLogin::AccountContact>& contacts,
            const std::vector<std::string>& groups) const;

  // True once this device told the server its default name, so a name the
  // user cleared later is not silently restored on the next launch.
  bool self_named() const { return self_named_; }
  void set_self_named(bool named) { self_named_ = named; }

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
  // Written by Load/self_named(), read by the GUI thread.
  mutable bool self_named_ = false;
};
}  // namespace crossdesk

#endif
