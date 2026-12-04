#include "runtime/device_login_ticket_store.h"

#include <nlohmann/json.hpp>
#include <utility>

#include "rd_log.h"
#include "runtime/device_identity_store.h"

namespace crossdesk {
namespace {
constexpr const char* kTokenKey = "device_login_ticket";
constexpr const char* kExpiresKey = "device_login_ticket_expires_at";
}  // namespace

DeviceLoginTicketStore::DeviceLoginTicketStore(std::filesystem::path directory)
    : directory_(std::move(directory)) {
  try {
    const auto document = device_identity_store::Read(directory_);
    if (!document || !document->is_object()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    ticket_.token = document->value(kTokenKey, std::string{});
    ticket_.expires_at = document->value(kExpiresKey, std::int64_t{0});
  } catch (const std::exception& error) {
    LOG_WARN("Cannot load the device login ticket: {}", error.what());
  }
}

DeviceLoginTicketStore::Ticket DeviceLoginTicketStore::Get() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return ticket_;
}

bool DeviceLoginTicketStore::Matches(const std::string& token) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !token.empty() && ticket_.token == token;
}

void DeviceLoginTicketStore::Set(const std::string& token, std::int64_t expires_at) {
  if (token.empty()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ticket_.token = token;
    ticket_.expires_at = expires_at;
    PersistLocked();
  }
  LOG_INFO("Device login ticket stored (expires_at={})", expires_at);
}

void DeviceLoginTicketStore::Touch(std::int64_t expires_at) {
  if (expires_at <= 0) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ticket_.expires_at = expires_at;
    PersistLocked();
  }
  LOG_INFO("Device login ticket renewed (expires_at={})", expires_at);
}

void DeviceLoginTicketStore::Clear() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ticket_.token.empty() && ticket_.expires_at == 0) return;
    ticket_ = Ticket{};
    PersistLocked();
  }
  LOG_INFO("Stored device login ticket dropped");
}

void DeviceLoginTicketStore::PersistLocked() {
  if (directory_.empty()) return;
  const auto token = ticket_.token;
  const auto expires_at = ticket_.expires_at;
  try {
    device_identity_store::Update(directory_,
        [&](nlohmann::json& document, bool) {
          if (!document.is_object()) document = nlohmann::json{{"version", 1}};
          if (token.empty()) {
            document.erase(kTokenKey);
            document.erase(kExpiresKey);
          } else {
            document[kTokenKey] = token;
            document[kExpiresKey] = expires_at;
          }
        });
  } catch (const std::exception& error) {
    LOG_WARN("Cannot persist the device login ticket: {}", error.what());
  }
}
}  // namespace crossdesk
