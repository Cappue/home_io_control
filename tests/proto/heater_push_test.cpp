/// @file heater_push_test.cpp
/// @brief Unit tests for hardened 2W heater push validation and rate limiting (proto_heater_push.h).

#include "proto_heater_push.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr uint8_t HUB_NODE[NODE_ID_SIZE] = {0xAA, 0xBB, 0xCC};
constexpr uint8_t SUB_NODE[NODE_ID_SIZE] = {0x11, 0x22, 0x33};
constexpr uint8_t OTHER_NODE[NODE_ID_SIZE] = {0x44, 0x55, 0x66};

IoFrame make_push_frame(const uint8_t dst[NODE_ID_SIZE], uint8_t cmd, std::initializer_list<uint8_t> payload,
                        bool is_2w = true) {
  IoFrame f{};
  init_frame(f, is_2w, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_dst(f, dst);
  set_src(f, SUB_NODE);
  std::vector<uint8_t> data(payload);
  set_cmd(f, cmd, data.data(), static_cast<uint8_t>(data.size()));
  return f;
}

}  // namespace

TEST(HeaterPushSecurity, AcceptsOnlyAllowlistedTelemetryRegistersMatchingHeaterCapabilities) {
  DeviceFeatures luminous_features{};
  luminous_features |= device_feature::OCCUPANCY;
  luminous_features |= device_feature::WINDOW_COMPANIONS;
  luminous_features |= device_feature::NIGHT_LIGHT;

  // Valid presence push (0x0110 = 1)
  const IoFrame ok_presence = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x10, 0x01});
  const auto res_presence = classify_heater_push_write(ok_presence, HUB_NODE, luminous_features);
  ASSERT_TRUE(res_presence.has_value());
  EXPECT_EQ(res_presence->fn, DeviceRegister::PRESENCE);

  // Valid brightness push (0x0142 = 1000 -> E8 03 little-endian)
  const IoFrame ok_bright = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x42, 0xE8, 0x03});
  const auto res_bright = classify_heater_push_write(ok_bright, HUB_NODE, luminous_features);
  ASSERT_TRUE(res_bright.has_value());
  EXPECT_EQ(res_bright->fn, DeviceRegister::NIGHT_LIGHT_BRIGHTNESS);

  // Security: spoofed OPERATING_MODE (0x0100) or COMFORT_SETPOINT (0x0103) MUST be refused!
  const IoFrame spoof_mode = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x00, 0x04});
  EXPECT_FALSE(classify_heater_push_write(spoof_mode, HUB_NODE, luminous_features).has_value());

  const IoFrame spoof_setpoint = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x03, 0x18, 0x01});
  EXPECT_FALSE(classify_heater_push_write(spoof_setpoint, HUB_NODE, luminous_features).has_value());

  // Security: trailing byte or out-of-bounds binary value (0x02) or wrong destination MUST be refused!
  const IoFrame bad_binary = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x10, 0x02});
  EXPECT_FALSE(classify_heater_push_write(bad_binary, HUB_NODE, luminous_features).has_value());

  const IoFrame trailing = make_push_frame(HUB_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x10, 0x01, 0x00});
  EXPECT_FALSE(classify_heater_push_write(trailing, HUB_NODE, luminous_features).has_value());

  const IoFrame wrong_dst = make_push_frame(OTHER_NODE, CMD_WRITE_PRIVATE, {0x0C, 0x61, 0x01, 0x10, 0x01});
  EXPECT_FALSE(classify_heater_push_write(wrong_dst, HUB_NODE, luminous_features).has_value());
}

TEST(HeaterPushSecurity, RateLimiterCapsOutboundAcksUnderFloodAndRecoversAfterWindow) {
  PushAckRateLimiter limiter;
  for (uint8_t i = 0; i < PushAckRateLimiter::MAX_ACKS_PER_WINDOW; i++) {
    EXPECT_TRUE(limiter.allow_ack(SUB_NODE, 1000U + i * 50U));
  }
  EXPECT_FALSE(limiter.allow_ack(SUB_NODE, 1500U)) << "5th ACK within 2 s window must be rate-limited";
  EXPECT_TRUE(limiter.allow_ack(OTHER_NODE, 1500U)) << "independent sub-node keeps its own quota";
  EXPECT_TRUE(limiter.allow_ack(SUB_NODE, 1000U + PushAckRateLimiter::WINDOW_MS))
      << "quota resets once the 2 s window elapses";
}
