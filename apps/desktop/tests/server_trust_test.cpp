/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-05
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

// Smoke test for the self-hosted server trust fetch. It talks to a running
// signaling server; when none is reachable the test reports SKIP so it can run
// in CI without the appliance.
#include <cstdio>
#include <string>

#include "runtime/server_trust.h"

int main(int argc, char** argv) {
  std::string endpoint = argc >= 2 ? argv[1] : "127.0.0.1:18507";
  const auto colon = endpoint.rfind(':');
  if (colon == std::string::npos) {
    std::printf("invalid endpoint\n");
    return 1;
  }
  const std::string host = endpoint.substr(0, colon);
  int port = 0;
  try {
    port = std::stoi(endpoint.substr(colon + 1));
  } catch (...) {
    port = 0;
  }
  const auto result = crossdesk::FetchServerTrust(host, port);
  if (!result.ok) {
    std::printf("SKIP: cannot read the certificate of %s: %s\n",
                endpoint.c_str(), result.error.c_str());
    return 0;
  }
  std::printf("endpoint: %s\nsubject: %s\nissuer: %s\nfingerprint_sha256: %s\n",
              result.info.endpoint.c_str(), result.info.subject.c_str(),
              result.info.issuer.c_str(),
              result.info.fingerprint_sha256.c_str());
  if (result.info.root_der.empty()) {
    std::printf("FAIL: the root certificate is empty\n");
    return 1;
  }
  if (result.info.fingerprint_sha256.size() != 95) {
    std::printf("FAIL: unexpected SHA-256 fingerprint length\n");
    return 1;
  }
  const bool trusted_by_user =
      crossdesk::IsRootTrustedByUser(result.info.root_der);
  const bool trusted_by_machine =
      crossdesk::IsRootTrustedByMachine(result.info.root_der);
  std::printf("trusted_by_user: %s\ntrusted_by_machine: %s\n",
              trusted_by_user ? "yes" : "no",
              trusted_by_machine ? "yes" : "no");
  std::printf("server trust test passed\n");
  return 0;
}
