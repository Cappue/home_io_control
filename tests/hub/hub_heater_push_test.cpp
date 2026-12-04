/// @file hub_heater_push_test.cpp
/// @brief Hub RX/TX integration tests for 2W heater push telemetry (`sub_node_id:` + CMD_WRITE_PRIVATE 0x20).

#include "decisions_status.h"
#include "hub_core.h"
#include "hub_internal.h"
#include "log_capture.h"
#include "proto_frame.h"
#include "proto_heater_push.h"
#include "reading_store.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// Node address of the heater "ABC123" configured below, as decisions::remote_poll_timer_id() takes it.
constexpr uint8_t HEATER_NODE[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

class HeaterPushTestHub : public test::TestableHubComponent {
 public:
  void configure_with_heater(MockRadio &radio, const std::string &heater_id = "ABC123",
                             const std::string &sub_node_id = "ABC122") {
    this->node_id_[0] = 0xC0;
    this->node_id_[1] = 0xFF;
    this->node_id_[2] = 0xEE;
    std::memcpy(this->system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
    this->initialized_ = true;
    this->radio_ = &radio;

    DeviceConfig cfg{};
    cfg.type = DeviceType::ELECTRICAL_HEATER;
    cfg.subtype = 1;
    cfg.model = DeviceModel::HEATER_WITH_LIGHT;
    cfg.entity_class = DeviceCapabilityClass::CLIMATE;
    cfg.push_sub_node_id = sub_node_id;
    this->add_device(heater_id, cfg);
  }
};

IoFrame build_push_frame(const uint8_t src[3], const uint8_t dst[3], const std::vector<uint8_t> &payload) {
  IoFrame frame{};
  init_frame(frame, /*is_2w=*/true, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_src(frame, src);
  set_dst(frame, dst);
  EXPECT_TRUE(set_cmd(frame, CMD_WRITE_PRIVATE, payload.data(), static_cast<uint8_t>(payload.size())));
  return frame;
}

}  // namespace

TEST(HubHeaterPush, AllowlistedPushStoresValueSendsAckSchedulesVerifyPollWithoutTouchingLinkHealthOrForeignLog) {
  esphome::test_clock::ManualClock clock(10000);
  MockRadio radio;
  radio.set_last_capture_rssi(-62);
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};
  const IoFrame push = build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x10, 0x01});

  test::LogCapture logs(/*with_text=*/true);
  RadioRxPacket pkt = test::make_rx_packet(push);
  pkt.freq_hz = FREQ_CH3;
  hub.process_received_packet_(pkt);

  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceRegister::PRESENCE), 1.0F);
  EXPECT_EQ(dev->last_seen_ms, 0U) << "unauthenticated push from sub_node_id must not stamp heater link health";
  EXPECT_EQ(dev->last_rssi_dbm, RSSI_UNKNOWN_DBM);
  const bool logged_as_foreign = std::any_of(logs.lines().begin(), logs.lines().end(), [](const auto &line) {
    return line.text.find("Heard a request from ABC122") != std::string::npos;
  });
  EXPECT_FALSE(logged_as_foreign) << "declared sub_node_id must not be logged as a foreign controller";

  ASSERT_EQ(radio.get_send_count(), 1) << "must send immediate 0x21 ACK";
  EXPECT_EQ(radio.get_tx_configs().at(0).freq_hz, FREQ_CH3) << "ACK must transmit on the arrival channel";
  IoFrame sent_ack{};
  ASSERT_TRUE(parse(radio.get_sent_data().at(0).data(),
                    static_cast<uint8_t>(radio.get_sent_data().at(0).size()), sent_ack));
  EXPECT_EQ(sent_ack.cmd, CMD_WRITE_PRIVATE_ACK);
  ASSERT_EQ(sent_ack.data_len, 2U);
  EXPECT_EQ(sent_ack.data[0], 0x0C);
  EXPECT_EQ(sent_ack.data[1], 0x61);

  EXPECT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE));
  EXPECT_EQ(hub.last_timeout_ms_, HEATER_PUSH_VERIFY_POLL_DELAY_MS)
      << "must arm post-push authenticated verification poll";
}

TEST(HubHeaterPush, HeatingModeAndSetpointPushesAreRejectedWithZeroAckAndZeroStateChange) {
  esphome::test_clock::ManualClock clock(20000);
  MockRadio radio;
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};

  // Attempt to inject OPERATING_MODE (0x0100) and COMFORT_SETPOINT (0x0103 = 25.0 C -> 0x00FA).
  hub.process_received_packet_(
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x00, 0x03})));
  hub.process_received_packet_(
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x03, 0x00, 0xFA})));

  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(radio.get_send_count(), 0);
  EXPECT_EQ(test::wire_read(*dev, DeviceRegister::OPERATING_MODE), -1);
  EXPECT_TRUE(std::isnan(test::number_read(*dev, DeviceRegister::COMFORT_SETPOINT)));
  EXPECT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE));
  EXPECT_EQ(hub.last_timeout_ms_, HEATER_PUSH_VERIFY_POLL_DELAY_MS)
      << "local panel push must arm authenticated verification poll within 5 s";
}

TEST(HubHeaterPush, BusyHubSuppressesAckAndRateLimiterCapsBurstAtFourPerWindow) {
  esphome::test_clock::ManualClock clock(30000);
  MockRadio radio;
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};
  const RadioRxPacket pkt =
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x10, 0x01}));

  hub.busy_ = true;
  hub.process_received_packet_(pkt);
  EXPECT_EQ(radio.get_send_count(), 0) << "must never transmit an ACK while radio work is already running";
  hub.busy_ = false;

  for (int i = 0; i < 6; ++i) {
    hub.process_received_packet_(pkt);
  }
  EXPECT_EQ(radio.get_send_count(), PushAckRateLimiter::MAX_ACKS_PER_WINDOW)
      << "burst inside 2000 ms window must cap outbound 0x21 ACKs at 4";

  esphome::test_clock::advance_ms(PushAckRateLimiter::WINDOW_MS);
  hub.process_received_packet_(pkt);
  EXPECT_EQ(radio.get_send_count(), PushAckRateLimiter::MAX_ACKS_PER_WINDOW + 1);
}

TEST(HubHeaterPush, RepeatedPushesNeverMoveTheAuthenticatedVerifyPollBack) {
  esphome::test_clock::ManualClock clock(40000);
  MockRadio radio;
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};
  const RadioRxPacket pkt =
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x10, 0x01}));
  const RadioRxPacket refused_pkt =
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x03, 0x00, 0xFA}));

  hub.process_received_packet_(pkt);
  ASSERT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE));
  ASSERT_EQ(hub.last_timeout_ms_, HEATER_PUSH_VERIFY_POLL_DELAY_MS);

  // A push stream (allowlisted or not) arriving before the read is due must leave the armed timer alone.
  hub.last_timeout_id_ = 0;
  esphome::test_clock::advance_ms(HEATER_PUSH_VERIFY_POLL_DELAY_MS - 1000);
  hub.process_received_packet_(pkt);
  hub.process_received_packet_(refused_pkt);
  EXPECT_EQ(hub.last_timeout_id_, 0U) << "a repeated push must not move the authenticated read back";

  // Once the armed read is due, the next push arms a fresh one.
  esphome::test_clock::advance_ms(1000);
  hub.process_received_packet_(pkt);
  EXPECT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE));
  EXPECT_EQ(hub.last_timeout_ms_, HEATER_PUSH_VERIFY_POLL_DELAY_MS);
}

TEST(HubHeaterPush, PushAfterAQuietPeriodOfMoreThanTwentyFourDaysStillArmsTheVerifyPoll) {
  esphome::test_clock::ManualClock clock(50000);
  MockRadio radio;
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};
  const RadioRxPacket pkt =
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x10, 0x01}));

  hub.process_received_packet_(pkt);
  ASSERT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE));

  hub.last_timeout_id_ = 0;
  esphome::test_clock::advance_ms(HEATER_PUSH_VERIFY_POLL_DELAY_MS + 0x80000000U);
  hub.process_received_packet_(pkt);
  EXPECT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE))
      << "a push 24.8 days after the previous one must still be verified";
  EXPECT_EQ(hub.last_timeout_ms_, HEATER_PUSH_VERIFY_POLL_DELAY_MS);
}

TEST(HubHeaterPush, PushStreamTriggersAtMostTheSharedBudgetOfVerifyPollsPerWindow) {
  esphome::test_clock::ManualClock clock(60000);
  MockRadio radio;
  HeaterPushTestHub hub;
  hub.configure_with_heater(radio, "ABC123", "ABC122");

  const uint8_t sub_node[3] = {0xAB, 0xC1, 0x22};
  const uint8_t own_node[3] = {0xC0, 0xFF, 0xEE};
  const RadioRxPacket pkt =
      test::make_rx_packet(build_push_frame(sub_node, own_node, {0x0C, 0x61, 0x01, 0x10, 0x01}));

  // One push each time the previous verify poll is due: every push would arm a new authenticated read.
  uint32_t armed = 0;
  for (uint32_t i = 0; i < PushVerifyPollGate::GLOBAL_WINDOW_MS / HEATER_PUSH_VERIFY_POLL_DELAY_MS; ++i) {
    hub.last_timeout_id_ = 0;
    hub.process_received_packet_(pkt);
    if (hub.last_timeout_id_ == decisions::remote_poll_timer_id(HEATER_NODE)) {
      ++armed;
    }
    esphome::test_clock::advance_ms(HEATER_PUSH_VERIFY_POLL_DELAY_MS);
  }
  EXPECT_EQ(armed, PushVerifyPollGate::MAX_ARMS_PER_WINDOW) << "the push stream is held to the shared budget";
  EXPECT_FLOAT_EQ(test::number_read(*hub.get_device("ABC123"), DeviceRegister::PRESENCE), 1.0F)
      << "a push refused a verify poll still stores its value until the regular poll";

  hub.last_timeout_id_ = 0;
  hub.process_received_packet_(pkt);
  EXPECT_EQ(hub.last_timeout_id_, decisions::remote_poll_timer_id(HEATER_NODE)) << "the budget resets after its window";
}

TEST(HubHeaterPush, DeviceRegistryRejectsReservedPushSubNodeIds) {
  for (const char *reserved : {"000000", "FFFFFF"}) {
    DeviceRegistry reg;
    DeviceConfig cfg{};
    cfg.type = DeviceType::ELECTRICAL_HEATER;
    cfg.subtype = 1;
    cfg.push_sub_node_id = reserved;
    reg.add("ABC123", cfg);
    EXPECT_TRUE(reg.resolve_push_heater(reserved).empty()) << reserved << " is not a usable node address";
  }
}

TEST(HubHeaterPush, DeviceRegistryRejectsDuplicateAndClashingPushSubNodeIds) {
  DeviceRegistry reg;

  DeviceConfig first{};
  first.type = DeviceType::ELECTRICAL_HEATER;
  first.subtype = 1;
  first.push_sub_node_id = "ABC122";
  reg.add("ABC123", first);
  EXPECT_EQ(reg.resolve_push_heater("ABC122"), "ABC123");

  // Second heater claiming the same sub_node_id must be rejected without overwriting the first.
  DeviceConfig duplicate_sub{};
  duplicate_sub.type = DeviceType::ELECTRICAL_HEATER;
  duplicate_sub.subtype = 1;
  duplicate_sub.push_sub_node_id = "ABC122";
  reg.add("DEF456", duplicate_sub);
  EXPECT_EQ(reg.resolve_push_heater("ABC122"), "ABC123");

  // Sub-node colliding with an already-registered main device ID must be rejected.
  DeviceConfig clashing_main{};
  clashing_main.type = DeviceType::ELECTRICAL_HEATER;
  clashing_main.subtype = 1;
  clashing_main.push_sub_node_id = "ABC123";
  reg.add("789ABC", clashing_main);
  EXPECT_TRUE(reg.resolve_push_heater("ABC123").empty());

  // Main device registered later with an ID previously claimed as sub_node_id evicts the stale sub_node_id.
  reg.add("ABC122");
  EXPECT_TRUE(reg.resolve_push_heater("ABC122").empty());
}
