/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-08
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CREDENTIAL_CACHE_H_
#define _CREDENTIAL_CACHE_H_

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crossdesk::credential_cache {
inline constexpr uint32_t kMagic = 0x33444358;
// Version 4 widens identity buffers from 16 to 64 bytes for complex passwords.
inline constexpr uint32_t kVersion = 4;

// Identity buffers hold "9digitID@password" (9 id + '@' + 64 password + NUL
// = 75 bytes; 80 gives alignment headroom). CacheV1/CacheV2 below are the
// widened in-memory/on-disk layout; CacheV3Legacy preserves the old sizes.
struct CacheV1 {
  char client_id_with_password[80];
  int language;
  // Reserved legacy slots: retain the on-disk cache layout.
  int legacy_video_quality;
  int legacy_video_frame_rate;
  int video_encode_format;
  bool legacy_enable_hardware_video_codec;
  bool enable_turn;
  bool enable_srtp;
  unsigned char key[16];
  unsigned char iv[16];
};

struct CacheV2 {
  char client_id_with_password[80];
  int language;
  // Reserved legacy slots: retain the on-disk cache layout.
  int legacy_video_quality;
  int legacy_video_frame_rate;
  int video_encode_format;
  bool legacy_enable_hardware_video_codec;
  bool enable_turn;
  bool enable_srtp;
  unsigned char key[16];
  unsigned char iv[16];
  char self_hosted_id[80];
};

struct CacheV3 {
  uint32_t magic;
  uint32_t version;
  CacheV2 base;
  char pending_identity[80];
  char pending_server_host[256];
  int pending_server_port;
  bool pending_self_hosted;
  char pending_request_id[64];
  uint32_t checksum;
};

// Exact version 3 on-disk layout (17-byte identity buffers). Kept only so a
// snapshot published before the buffers widened can be migrated on read.
struct CacheV3Legacy {
  uint32_t magic;
  uint32_t version;
  char client_id_with_password[17];
  int language;
  // Reserved legacy slots: retain the on-disk cache layout.
  int legacy_video_quality;
  int legacy_video_frame_rate;
  int video_encode_format;
  bool legacy_enable_hardware_video_codec;
  bool enable_turn;
  bool enable_srtp;
  unsigned char key[16];
  unsigned char iv[16];
  char self_hosted_id[17];
  char pending_identity[17];
  char pending_server_host[256];
  int pending_server_port;
  bool pending_self_hosted;
  char pending_request_id[64];
  uint32_t checksum;
};

static_assert(sizeof(CacheV3Legacy) == 448,
              "Version 3 cache layout must match the published snapshots");

inline uint32_t Checksum(const void* data, size_t size) {
  const auto* bytes = static_cast<const unsigned char*>(data);
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 16777619u; }
  return hash;
}
inline bool Valid(const CacheV3& cache) {
  return cache.magic == kMagic && cache.version == kVersion &&
      cache.checksum == Checksum(&cache, offsetof(CacheV3, checksum));
}
inline bool ValidLegacy(const CacheV3Legacy& cache) {
  return cache.magic == kMagic && cache.version == 3 &&
      cache.checksum == Checksum(&cache, offsetof(CacheV3Legacy, checksum));
}

// Version 3 stored 17-byte identity buffers; version 4 widened them so a
// full 9-digit ID plus 64-character password still NUL terminates. Machines
// that published a snapshot before the widening keep the old layout, so lift
// it into the current one instead of rejecting the machine identity.
inline CacheV3 Upgrade(const CacheV3Legacy& legacy) {
  CacheV3 cache{};
  cache.magic = kMagic;
  cache.version = kVersion;
  std::strncpy(cache.base.client_id_with_password, legacy.client_id_with_password,
               sizeof(cache.base.client_id_with_password) - 1);
  cache.base.language = legacy.language;
  cache.base.legacy_video_quality = legacy.legacy_video_quality;
  cache.base.legacy_video_frame_rate = legacy.legacy_video_frame_rate;
  cache.base.video_encode_format = legacy.video_encode_format;
  cache.base.legacy_enable_hardware_video_codec =
      legacy.legacy_enable_hardware_video_codec;
  cache.base.enable_turn = legacy.enable_turn;
  cache.base.enable_srtp = legacy.enable_srtp;
  std::memcpy(cache.base.key, legacy.key, sizeof(cache.base.key));
  std::memcpy(cache.base.iv, legacy.iv, sizeof(cache.base.iv));
  std::strncpy(cache.base.self_hosted_id, legacy.self_hosted_id,
               sizeof(cache.base.self_hosted_id) - 1);
  std::strncpy(cache.pending_identity, legacy.pending_identity,
               sizeof(cache.pending_identity) - 1);
  std::strncpy(cache.pending_server_host, legacy.pending_server_host,
               sizeof(cache.pending_server_host) - 1);
  cache.pending_server_port = legacy.pending_server_port;
  cache.pending_self_hosted = legacy.pending_self_hosted;
  std::strncpy(cache.pending_request_id, legacy.pending_request_id,
               sizeof(cache.pending_request_id) - 1);
  cache.checksum = Checksum(&cache, offsetof(CacheV3, checksum));
  return cache;
}

}  // namespace crossdesk::credential_cache

#endif