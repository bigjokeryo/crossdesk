/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CAPTCHA_CLIENT_H_
#define _CAPTCHA_CLIENT_H_

#include <cstdint>
#include <string>
#include <vector>

namespace crossdesk::captcha_client {

// One slide-puzzle challenge, already decoded to RGBA8 pixels for the UI.
struct Challenge {
  std::string challenge_id;
  int image_width = 0;
  int image_height = 0;
  int tile_width = 0;
  int tile_height = 0;
  // Where the puzzle piece is displayed first (the server draws the hole at
  // display_y; display_x is only the starting position of the piece).
  int display_x = 0;
  int display_y = 0;
  int ttl_seconds = 0;
  std::vector<std::uint8_t> master_rgba;
  std::vector<std::uint8_t> tile_rgba;
};

struct ChallengeResult {
  enum class Status { ok, disabled, busy, failed };

  Status status = Status::failed;
  int retry_after = 0;
  std::string error;
  Challenge challenge;

  bool ok() const { return status == Status::ok; }
};

struct VerifyResult {
  enum class Status { ok, mismatch, expired, disabled, busy, failed };

  Status status = Status::failed;
  int retry_after = 0;
  int expires_in = 0;
  std::string ticket;
  std::string error_code;
  std::string error;

  bool ok() const { return status == Status::ok; }
};

// base_url is the signaling server origin, "https://host:port" (no trailing
// slash and no path): the puzzle endpoints are served on the same listener as
// the signaling websocket.
ChallengeResult FetchChallenge(const std::string& base_url);

// The answer is the final X of the puzzle piece and the row the server drew the
// hole at (display_y). Every verify consumes the challenge, successful or not.
VerifyResult VerifyAnswer(const std::string& base_url, const std::string& challenge_id,
                          int tile_x, int tile_y);

// Exposed for tests and for the panel that must rebuild images from a stored
// response.
std::vector<std::uint8_t> DecodeBase64(const std::string& text);
bool DecodeImage(const std::vector<std::uint8_t>& encoded,
                 std::vector<std::uint8_t>* rgba, int* width, int* height);
}  // namespace crossdesk::captcha_client

#endif
