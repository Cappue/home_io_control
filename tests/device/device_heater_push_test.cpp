/// @file device_heater_push_test.cpp
/// @brief Unit tests for hardened 2W heater push validation and rate limiting (device_heater_push.h).

#include "device_heater_push.h"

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

TEST(HeaterPushSecurity, RateLimiterCapsTotalAcksAcrossEverySubNodeOverTheLongWindow) {
  PushAckRateLimiter limiter;
  const uint32_t start = 5000U;
  uint8_t node[NODE_ID_SIZE] = {0x70, 0x00, 0x00};

  // A flood refused by its own per-source window consumes none of the shared budget.
  for (uint8_t i = 0; i < 3U * PushAckRateLimiter::MAX_ACKS_PER_WINDOW; i++) {
    (void) limiter.allow_ack(SUB_NODE, start);
  }
  uint32_t allowed = PushAckRateLimiter::MAX_ACKS_PER_WINDOW;

  // Fresh sources (each within its own quota) are served until the shared budget runs out.
  while (allowed < PushAckRateLimiter::MAX_GLOBAL_ACKS_PER_WINDOW) {
    node[2]++;
    ASSERT_TRUE(limiter.allow_ack(node, start + 10U)) << "source #" << static_cast<unsigned>(node[2]);
    allowed++;
  }
  node[2]++;
  EXPECT_FALSE(limiter.allow_ack(node, start + 10U)) << "a new sub-node cannot exceed the shared budget";
  EXPECT_FALSE(limiter.allow_ack(OTHER_NODE, start + PushAckRateLimiter::WINDOW_MS + 10U))
      << "the shared budget outlives the short per-source window";
  EXPECT_TRUE(limiter.allow_ack(OTHER_NODE, start + PushAckRateLimiter::GLOBAL_WINDOW_MS))
      << "the shared budget resets once its long window elapses";
}

TEST(HeaterPushSecurity, VerifyPollGateArmsOncePerBurstPerHeaterAndAgainOnceDue) {
  PushVerifyPollGate gate;
  const uint32_t delay = HEATER_PUSH_VERIFY_POLL_DELAY_MS;

  EXPECT_TRUE(gate.should_arm("ABC123", 1000U, delay)) << "the first push of a burst arms the verify poll";
  EXPECT_FALSE(gate.should_arm("ABC123", 1000U + delay - 1U, delay)) << "later pushes never move it back";
  EXPECT_TRUE(gate.should_arm("DEF456", 1000U + delay - 1U, delay)) << "each heater has its own poll";
  EXPECT_TRUE(gate.should_arm("ABC123", 1000U + delay, delay)) << "a push once the poll is due arms a new one";

  // millis() wrap-around: a poll armed just before the wrap stays pending until its due time after it.
  const uint32_t near_wrap = 0xFFFFF000U;
  EXPECT_TRUE(gate.should_arm("WRAP01", near_wrap, delay));
  EXPECT_FALSE(gate.should_arm("WRAP01", near_wrap + 4000U, delay));
  EXPECT_TRUE(gate.should_arm("WRAP01", near_wrap + delay, delay));
}

TEST(HeaterPushSecurity, VerifyPollGateStillArmsAfterAQuietPeriodOfHalfTheMillisRangeOrMore) {
  const uint32_t delay = HEATER_PUSH_VERIFY_POLL_DELAY_MS;
  // 24.8 days (2^31 ms) past the due time, 30 days, and just under the 49.7-day millis() period: a signed comparison
  // with the stored due time reads each of them as "still pending" and refuses to verify for another 24.8 days.
  for (const uint32_t quiet_ms : {0x80000000U, 0x80000001U, 2592000000U, 0xFFFFE000U}) {
    PushVerifyPollGate gate;
    ASSERT_TRUE(gate.should_arm("ABC123", 1000U, delay));
    EXPECT_TRUE(gate.should_arm("ABC123", 1000U + delay + quiet_ms, delay)) << "quiet for " << quiet_ms << " ms";
  }
}

TEST(HeaterPushSecurity, VerifyPollGateCapsPollsAcrossEveryHeaterOverTheLongWindow) {
  PushVerifyPollGate gate;
  const uint32_t delay = HEATER_PUSH_VERIFY_POLL_DELAY_MS;
  const uint32_t start = 1000U;

  // A stream spread over five heaters, each push arriving once its heater's own poll is due: only the shared budget
  // bounds the authenticated reads it triggers.
  uint32_t armed = 0;
  for (uint32_t round = 0; round < 3U; ++round) {
    for (const char *heater : {"H1", "H2", "H3", "H4", "H5"}) {
      if (gate.should_arm(heater, start + round * delay, delay)) {
        ++armed;
      }
    }
  }
  EXPECT_EQ(armed, PushVerifyPollGate::MAX_ARMS_PER_WINDOW);
  EXPECT_FALSE(gate.should_arm("H2", start + PushVerifyPollGate::GLOBAL_WINDOW_MS - 1U, delay))
      << "the shared budget holds for its whole window";
  EXPECT_TRUE(gate.should_arm("H2", start + PushVerifyPollGate::GLOBAL_WINDOW_MS, delay))
      << "the shared budget resets once its window elapses";
}
