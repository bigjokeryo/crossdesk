/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-06
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _ADDRESS_BOOK_NAMING_H_
#define _ADDRESS_BOOK_NAMING_H_

#include <string>
#include <vector>

#include "runtime/device_login.h"

namespace crossdesk {

// Sanitizes a proposed address book alias the way the server validates it:
// control characters removed, outer spaces trimmed, at most 32 UTF-8 bytes.
std::string SanitizeContactAlias(const std::string& value);

// Returns the alias this device should publish in the account address book on
// its first login, or an empty string when nothing should be sent: the user
// already named the device (naming flag set), the server already carries a
// name, this device is not part of the delivered book, or no usable computer
// name exists.
std::string FirstLoginDeviceAlias(
    const std::vector<DeviceLogin::AccountContact>& contacts,
    const std::string& self_device_id, const std::string& host_name,
    bool already_named);

}  // namespace crossdesk

#endif
