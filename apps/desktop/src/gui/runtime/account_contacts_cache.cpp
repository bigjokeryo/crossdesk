/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-06
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "runtime/account_contacts_cache.h"

#include <fstream>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#include "rd_log.h"

namespace crossdesk {
namespace {

constexpr int kCacheVersion = 1;
constexpr const char* kTemporarySuffix = ".tmp";

bool WriteAtomically(const std::filesystem::path& path, const std::string& text) {
  std::error_code error;
  if (path.has_parent_path())
    std::filesystem::create_directories(path.parent_path(), error);
  auto temporary = path;
  temporary += kTemporarySuffix;
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file) {
      file.close();
      std::filesystem::remove(temporary, error);
      return false;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    // Windows refuses to replace an existing file; the content was already
    // written to the temporary, so retry once without it.
    std::filesystem::remove(path, error);
    error.clear();
    std::filesystem::rename(temporary, path, error);
  }
  if (error) {
    std::filesystem::remove(temporary, error);
    return false;
  }
  return true;
}

}  // namespace

AccountContactsCache::AccountContactsCache(std::filesystem::path path)
    : path_(std::move(path)) {}

bool AccountContactsCache::Load(std::vector<DeviceLogin::AccountContact>* contacts,
                                std::string* account, std::string* server,
                                std::vector<std::string>* groups) const {
  if (!contacts) return false;
  std::ifstream file(path_, std::ios::binary);
  if (!file) return false;
  const auto doc = nlohmann::json::parse(file, nullptr, false);
  if (doc.is_discarded() || !doc.is_object() ||
      doc.value("version", 0) != kCacheVersion ||
      !doc.contains("contacts") || !doc["contacts"].is_array())
    return false;
  std::vector<DeviceLogin::AccountContact> parsed;
  for (const auto& entry : doc["contacts"]) {
    if (!entry.is_object()) continue;
    DeviceLogin::AccountContact contact;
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
  *contacts = std::move(parsed);
  if (account) *account = doc.value("account", std::string{});
  if (server) *server = doc.value("server", std::string{});
  if (groups) {
    std::vector<std::string> parsed_groups;
    if (doc.contains("groups") && doc["groups"].is_array()) {
      for (const auto& entry : doc["groups"]) {
        if (!entry.is_string()) continue;
        const std::string group = entry.get<std::string>();
        if (group.empty() || group.size() > 64 ||
            group.find_first_of(std::string("\0\r\n\t", 4)) != std::string::npos)
          continue;
        parsed_groups.push_back(group);
      }
    }
    *groups = std::move(parsed_groups);
  }
  self_named_ = doc.value("self_named", false);
  return true;
}

bool AccountContactsCache::Save(
    const std::string& server, const std::string& account,
    const std::vector<DeviceLogin::AccountContact>& contacts,
    const std::vector<std::string>& groups) const {
  try {
    nlohmann::json doc{{"version", kCacheVersion},
                       {"server", server},
                       {"account", account},
                       {"self_named", self_named_},
                       {"contacts", nlohmann::json::array()},
                       {"groups", nlohmann::json::array()}};
    for (const auto& contact : contacts) {
      doc["contacts"].push_back({{"device_id", contact.device_id},
                                 {"relation", contact.relation},
                                 {"online", contact.online},
                                 {"last_connected_at", contact.last_connected_at},
                                 {"alias", contact.alias},
                                 {"group", contact.group}});
    }
    for (const auto& group : groups) doc["groups"].push_back(group);
    if (!WriteAtomically(path_, doc.dump(2))) {
      LOG_WARN("Could not write the account contacts cache [{}]",
               path_.string());
      return false;
    }
    return true;
  } catch (...) {
    return false;
  }
}
}  // namespace crossdesk
