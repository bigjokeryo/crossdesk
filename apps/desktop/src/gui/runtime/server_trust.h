/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-05
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _SERVER_TRUST_H_
#define _SERVER_TRUST_H_

#include <cstdint>
#include <string>
#include <vector>

namespace crossdesk {

// The TLS identity of the configured signaling server. It is fetched without
// certificate verification only to learn which root the machine trust store is
// missing: a self-hosted appliance signs its own server certificate, and the
// SYSTEM host process cannot see a root that was installed for the interactive
// user. No application data is exchanged during the fetch, so callers must
// show the fingerprint to the user before installing the root.
struct ServerTrustInfo {
  std::string endpoint;  // "host:port"
  std::string subject;
  std::string issuer;
  std::string fingerprint_sha256;  // "AA:BB:..."
  std::vector<std::uint8_t> root_der;
  // Set when the chain ends at a CA certificate instead of a self-signed root
  // (ACME, commercial CAs). Such anchors ship with the operating system, so
  // the SYSTEM host verifies the server without installing anything.
  bool public_chain = false;
};

struct ServerTrustResult {
  bool ok = false;
  ServerTrustInfo info;
  std::string error;
};

// Reads the certificate chain the server presents and returns its last
// certificate, which must be the self-signed root of the appliance.
ServerTrustResult FetchServerTrust(const std::string& host, int port);

bool IsRootTrustedByMachine(const std::vector<std::uint8_t>& der);
bool IsRootTrustedByUser(const std::vector<std::uint8_t>& der);

// Installs the DER root into the machine Root store. Requires elevation.
bool InstallRootForMachine(const std::vector<std::uint8_t>& der, std::string* error);

bool IsProcessElevated();
// Relaunches this executable with `arguments` through the UAC prompt.
bool RelaunchElevated(const std::string& arguments, std::string* error);

}  // namespace crossdesk

#endif
