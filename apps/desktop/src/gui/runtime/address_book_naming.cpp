/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-06
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "runtime/address_book_naming.h"

#include <algorithm>

namespace crossdesk {
namespace {

constexpr std::size_t kMaxAliasBytes = 32;

// Returns the length that keeps the first `limit` bytes a valid UTF-8 prefix.
std::size_t Utf8PrefixLength(const std::string& value, std::size_t limit) {
  std::size_t length = std::min(value.size(), limit);
  while (length > 0 && length < value.size() &&
         (static_cast<unsigned char>(value[length]) & 0xC0) == 0x80) {
    --length;
  }
  return length;
}

}  // namespace

std::string SanitizeContactAlias(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (const char c : value) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7F) continue;
    out.push_back(c);
  }
  const auto first = out.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  const auto last = out.find_last_not_of(' ');
  out = out.substr(first, last - first + 1);
  out.resize(Utf8PrefixLength(out, kMaxAliasBytes));
  const auto end = out.find_last_not_of(' ');
  if (end == std::string::npos) return {};
  out.resize(end + 1);
  return out;
}

std::string FirstLoginDeviceAlias(
    const std::vector<DeviceLogin::AccountContact>& contacts,
    const std::string& self_device_id, const std::string& host_name,
    bool already_named) {
  if (already_named || self_device_id.empty()) return {};
  const auto contact = std::find_if(
      contacts.begin(), contacts.end(),
      [&](const auto& c) { return c.device_id == self_device_id; });
  if (contact == contacts.end() || !contact->alias.empty()) return {};
  return SanitizeContactAlias(host_name);
}

}  // namespace crossdesk
