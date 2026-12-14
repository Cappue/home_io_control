/// @file heating_control_pin_test.cpp
/// @brief Pins the `heating_control` action: every function it offers with good and bad values, the
/// spellings it accepts, the messages it answers with, the order those messages come in and the exact
/// frames it sends. The literals are the contract of the action; they change only where a decision record
/// changes a rule.

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include "management_test_fixture.h"
#include "reading_store.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

/// What one run of the action did.
struct ActionRun {
  ManagementActionResult result;
  size_t frames_sent{0};
  uint8_t command{0};
  std::vector<uint8_t> payload;  ///< The data of the one frame sent; empty when none was.
};

/// How the device the action addresses is set up.
enum class Rig : uint8_t {
  RADIATOR,     ///< An electric heater with an adjustable setpoint (private registers, a programme).
  TOWEL_DRYER,  ///< The same type, as a towel dryer.
  LEVELS,       ///< An electric heater commanded with heating levels.
  SHUTTER,      ///< Not a climate device.
};

/// Run the action on a rig; the heater acknowledges every register request with `reply_value` bytes.
ActionRun run_action(const std::string &function, const std::string &value, Rig rig = Rig::RADIATOR,
                     const std::vector<uint8_t> &read_value = {0x01}) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  IoDevice *dev = component.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  switch (rig) {
    case Rig::RADIATOR:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1);
      break;
    case Rig::TOWEL_DRYER:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
      break;
    case Rig::LEVELS:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 0);
      break;
    case Rig::SHUTTER:
      test::set_kind(*dev, DeviceType::ROLLER_SHUTTER);
      break;
  }
  // One reply for the one request: a set is acknowledged, a read answers the sensor's value.
  std::vector<uint8_t> reply = {0x0C, 0x60, 0x01, 0x0E};
  reply.insert(reply.end(), read_value.begin(), read_value.end());
  radio.queue_rx(frame_to_packet(
      test::make_device_reply(component.node_id_, CMD_WRITE_PRIVATE_ACK, reply, test::DEVICE_ABC123_ID)));

  ActionRun run;
  run.result = component.management_actions_.heating_control("ABC123", function, value);
  run.frames_sent = radio.get_sent_data().size();
  if (run.frames_sent > 0) {
    const auto &tx = radio.get_sent_data().front();
    IoFrame sent{};
    EXPECT_TRUE(parse(tx.data(), static_cast<uint8_t>(tx.size()), sent));
    run.command = sent.cmd;
    run.payload.assign(sent.data, sent.data + sent.data_len);
  }
  return run;
}

/// The register's name in a function name: "set_comfort_setpoint" is the function of "comfort_setpoint". A duration is
/// set under the name of its setting and written to the register that counts the run down.
std::string register_name_of(const std::string &function) {
  if (function == "set_boost_duration")
    return "boost_remaining";
  if (function == "set_drying_duration")
    return "drying_remaining";
  return function.substr(function.find('_') + 1);
}

/// A value the action accepts and the frame it sends for it.
struct Accepted {
  const char *function;
  const char *value;
  std::vector<uint8_t> payload;
};

/// A value the action refuses with a message, sending nothing.
struct Refused {
  const char *function;
  const char *value;
  const char *message;
};

constexpr const char *NOT_A_NUMBER = "temperature must be a number in degrees Celsius";
constexpr const char *OUT_OF_RANGE = "temperature must be between 7.0 and 28.0";
constexpr const char *MODE_MESSAGE = "mode must be one of auto, manual, prog, off";
constexpr const char *PRESENCE_MESSAGE = "presence must be 'on' or 'off'";
constexpr const char *DETECTION_MESSAGE = "open-window detection must be 'on' or 'off'";

}  // namespace

TEST(HeatingControlPin, EveryFunctionSendsItsExactFrameForAGoodValue) {
  const std::vector<Accepted> cases = {
      {"read_paired_devices", "", {0x0C, 0x60, 0x01, 0x2C}},
      {"read_paired_devices", "anything", {0x0C, 0x60, 0x01, 0x2C}},
      {"read_setpoint_block", "", {0x0C, 0x60, 0x01, 0x30}},
      {"read_setpoint_block", "ignored", {0x0C, 0x60, 0x01, 0x30}},
      {"set_comfort_setpoint", "7", {0x0C, 0x61, 0x01, 0x03, 0x46, 0x00}},
      {"set_comfort_setpoint", "7.0", {0x0C, 0x61, 0x01, 0x03, 0x46, 0x00}},
      {"set_comfort_setpoint", "20.5", {0x0C, 0x61, 0x01, 0x03, 0xCD, 0x00}},
      {"set_comfort_setpoint", "20.55", {0x0C, 0x61, 0x01, 0x03, 0xCE, 0x00}},
      {"set_comfort_setpoint", "28", {0x0C, 0x61, 0x01, 0x03, 0x18, 0x01}},
      {"set_derogated_setpoint", "17.5", {0x0C, 0x61, 0x01, 0x1D, 0xAF, 0x00}},
      {"set_derogated_setpoint", "7", {0x0C, 0x61, 0x01, 0x1D, 0x46, 0x00}},
      {"set_derogated_setpoint", "28", {0x0C, 0x61, 0x01, 0x1D, 0x18, 0x01}},
      {"set_derogated_setpoint", "0", {0x0C, 0x61, 0x01, 0x1D, 0x00, 0x00}},
      {"set_operating_mode", "auto", {0x0C, 0x61, 0x01, 0x00, 0x00}},
      {"set_operating_mode", "manual", {0x0C, 0x61, 0x01, 0x00, 0x01}},
      {"set_operating_mode", "prog", {0x0C, 0x61, 0x01, 0x00, 0x02}},
      {"set_operating_mode", "off", {0x0C, 0x61, 0x01, 0x00, 0x04}},
      {"set_presence", "on", {0x0C, 0x61, 0x01, 0x10, 0x01}},
      {"set_presence", "off", {0x0C, 0x61, 0x01, 0x10, 0x00}},
      {"set_open_window_detection", "on", {0x0C, 0x61, 0x01, 0x06, 0x01}},
      {"set_open_window_detection", "off", {0x0C, 0x61, 0x01, 0x06, 0x00}},
  };
  for (const Accepted &c : cases) {
    const ActionRun run = run_action(c.function, c.value);
    EXPECT_TRUE(run.result.success) << c.function << " " << c.value << ": " << run.result.message;
    EXPECT_FALSE(run.result.verified) << c.function << " is an ack, not a read-back";
    EXPECT_EQ(run.result.message, "heating " + register_name_of(c.function) + " acknowledged by device");
    EXPECT_EQ(run.frames_sent, 1u) << c.function << " " << c.value;
    EXPECT_EQ(run.command, CMD_WRITE_PRIVATE) << c.function << " " << c.value;
    EXPECT_EQ(run.payload, c.payload) << c.function << " " << c.value;
  }
}

TEST(HeatingControlPin, ATowelDryersCentralHeatingModeIsNoFunctionAndNothingIsSent) {
  // The ADELIS 2 M refuses the write in both directions (issue #243): the register is read only, so the action has
  // no function for it.
  for (const char *value : {"on", "off"}) {
    const ActionRun run = run_action("set_central_heating_mode", value, Rig::TOWEL_DRYER);
    EXPECT_FALSE(run.result.success) << value;
    EXPECT_EQ(run.frames_sent, 0u) << value;
  }
}

TEST(HeatingControlPin, ACommandTheHubRefusesIsAnsweredAsNotSentAndNotAsUnacknowledged) {
  // A towel dryer's duration is bounded by the maximum the dryer reported; none is stored here, so nothing goes out.
  const ActionRun run = run_action("set_boost_duration", "30", Rig::TOWEL_DRYER);

  EXPECT_FALSE(run.result.success);
  EXPECT_EQ(run.result.message, "heating boost_remaining command not sent; the log says why");
  EXPECT_EQ(run.frames_sent, 0u);
}

TEST(HeatingControlPin, ARegisterOfACapabilityIsRefusedOnAKindWithoutItAndNothingIsSent) {
  // A register that is a reading of a capability exists only on a kind that has the capability: the towel dryer's
  // settings are no radiator's, and a radiator's window and presence settings are no towel dryer's.
  struct Case {
    const char *function;
    const char *value;
    Rig rig;
  };
  for (const Case &c :
       {Case{"set_boost_duration", "30", Rig::RADIATOR}, Case{"set_drying_duration", "60", Rig::RADIATOR},
        Case{"set_presence", "on", Rig::TOWEL_DRYER}, Case{"set_open_window_detection", "on", Rig::TOWEL_DRYER},
        Case{"read_window_open", "", Rig::TOWEL_DRYER}}) {
    const ActionRun run = run_action(c.function, c.value, c.rig);
    EXPECT_FALSE(run.result.success) << c.function;
    EXPECT_EQ(run.result.message, "this kind of device has no " + register_name_of(c.function)) << c.function;
    EXPECT_EQ(run.frames_sent, 0u) << c.function;
  }
}

TEST(HeatingControlPin, TheWindowSensorIsReadAndReported) {
  for (const auto &[reply_value, text] : {std::pair<uint8_t, const char *>{0x01, "open"}, {0x00, "closed"}}) {
    const ActionRun run = run_action("read_window_open", "", Rig::RADIATOR, {reply_value});
    EXPECT_TRUE(run.result.success);
    EXPECT_FALSE(run.result.verified);
    EXPECT_EQ(run.result.message, std::string("heating window_open: window ") + text);
    ASSERT_EQ(run.frames_sent, 1u);
    EXPECT_EQ(run.payload, (std::vector<uint8_t>{0x0C, 0x60, 0x01, 0x0E}));
  }
  const ActionRun ignored = run_action("read_window_open", "whatever");
  EXPECT_TRUE(ignored.result.success) << "the value of a read is ignored";
}

TEST(HeatingControlPin, ATemperatureThatIsNotANumberIsRefusedBeforeAnyDeviceCheck) {
  for (const char *function : {"set_comfort_setpoint", "set_derogated_setpoint"}) {
    for (const char *value :
         {"", " ", "warm", "nan", "NaN", "inf", "-inf", "infinity", "21abc", "21,5", "1e999", "--5", "5 5"}) {
      const ActionRun run = run_action(function, value);
      EXPECT_FALSE(run.result.success) << function << " '" << value << "'";
      EXPECT_EQ(run.result.message, NOT_A_NUMBER) << function << " '" << value << "'";
      EXPECT_EQ(run.frames_sent, 0u) << function << " '" << value << "'";
    }
  }
}

TEST(HeatingControlPin, ATemperatureOutsideSevenToTwentyEightIsRefusedWithTheRange) {
  for (const char *function : {"set_comfort_setpoint", "set_derogated_setpoint"}) {
    for (const char *value : {"6.9", "6.95", "28.05", "28.1", "100", "-5", "1e30"}) {
      const ActionRun run = run_action(function, value);
      EXPECT_FALSE(run.result.success) << function << " '" << value << "'";
      EXPECT_EQ(run.result.message, OUT_OF_RANGE) << function << " '" << value << "'";
      EXPECT_EQ(run.frames_sent, 0u) << function << " '" << value << "'";
    }
  }
  for (const char *value : {"0", "0.0", "-0", "0.5"}) {
    const ActionRun run = run_action("set_comfort_setpoint", value);
    EXPECT_EQ(run.result.message, OUT_OF_RANGE) << "set_comfort_setpoint zero is no setpoint: '" << value << "'";
  }
}

TEST(HeatingControlPin, ATemperatureAcceptsTheSpellingsStrtofReads) {
  for (const char *value : {" 21 ", "21.0", "+21", "2.1e1", "21."}) {
    const ActionRun run = run_action("set_comfort_setpoint", value);
    EXPECT_TRUE(run.result.success) << "'" << value << "'";
    EXPECT_EQ(run.payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x03, 0xD2, 0x00})) << "'" << value << "'";
  }
}

TEST(HeatingControlPin, AnyValueThatEqualsZeroCancelsAnOverride) {
  for (const char *value : {"0", " 0 ", "0.0", "-0", "00", "0e0", "+0"}) {
    const ActionRun run = run_action("set_derogated_setpoint", value);
    EXPECT_TRUE(run.result.success) << "'" << value << "'";
    EXPECT_EQ(run.payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x1D, 0x00, 0x00})) << "'" << value << "'";
  }
}

TEST(HeatingControlPin, ANamedValueIsCaseFoldedAndTrimmedAndAnythingElseIsRefused) {
  for (const char *value : {"AUTO", " Auto ", "auto\t"})
    EXPECT_EQ(run_action("set_operating_mode", value).payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x00, 0x00}))
        << value;
  for (const char *value : {"ON", " On "})
    EXPECT_EQ(run_action("set_presence", value).payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x10, 0x01})) << value;
  for (const char *value : {"OFF", " off "})
    EXPECT_EQ(run_action("set_open_window_detection", value).payload,
              (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x06, 0x00}))
        << value;

  const std::vector<Refused> refused = {
      {"set_operating_mode", "", MODE_MESSAGE},
      {"set_operating_mode", "heat", MODE_MESSAGE},
      {"set_operating_mode", "sideways", MODE_MESSAGE},
      {"set_operating_mode", "external", MODE_MESSAGE},
      {"set_operating_mode", "0", MODE_MESSAGE},
      {"set_operating_mode", "1", MODE_MESSAGE},
      {"set_operating_mode", "3", MODE_MESSAGE},
      {"set_operating_mode", "4", MODE_MESSAGE},
      {"set_operating_mode", "au to", MODE_MESSAGE},
      {"set_presence", "", PRESENCE_MESSAGE},
      {"set_presence", "1", PRESENCE_MESSAGE},
      {"set_presence", "0", PRESENCE_MESSAGE},
      {"set_presence", "true", PRESENCE_MESSAGE},
      {"set_presence", "maybe", PRESENCE_MESSAGE},
      {"set_open_window_detection", "", DETECTION_MESSAGE},
      {"set_open_window_detection", "1", DETECTION_MESSAGE},
      {"set_open_window_detection", "ajar", DETECTION_MESSAGE},
      {"set_open_window_detection", "yes", DETECTION_MESSAGE},
  };
  for (const Refused &c : refused) {
    const ActionRun run = run_action(c.function, c.value);
    EXPECT_FALSE(run.result.success) << c.function << " '" << c.value << "'";
    EXPECT_EQ(run.result.message, c.message) << c.function << " '" << c.value << "'";
    EXPECT_EQ(run.frames_sent, 0u) << c.function << " '" << c.value << "'";
  }
}

TEST(HeatingControlPin, TheFunctionNameIsCaseFoldedAndTrimmed) {
  for (const char *name : {"SET_OPERATING_MODE", "  set_operating_mode  ", "Set_Operating_Mode"}) {
    const ActionRun run = run_action(name, "manual");
    EXPECT_TRUE(run.result.success) << name;
    EXPECT_EQ(run.result.message, "heating operating_mode acknowledged by device");
    EXPECT_EQ(run.payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x00, 0x01})) << name;
  }
}

TEST(HeatingControlPin, ARetiredNameSendsTheFrameOfItsReplacementAndNamesTheReplacement) {
  struct Retired {
    const char *old_name;
    const char *new_name;
    const char *value;
    std::vector<uint8_t> payload;
  };
  const std::vector<Retired> retired = {
      {"power_on", "read_paired_devices", "", {0x0C, 0x60, 0x01, 0x2C}},
      {"midnight_sync", "read_setpoint_block", "", {0x0C, 0x60, 0x01, 0x30}},
      {"set_temperature", "set_comfort_setpoint", "20.5", {0x0C, 0x61, 0x01, 0x03, 0xCD, 0x00}},
      {"set_mode", "set_operating_mode", "prog", {0x0C, 0x61, 0x01, 0x00, 0x02}},
      {"set_derogation", "set_derogated_setpoint", "17.5", {0x0C, 0x61, 0x01, 0x1D, 0xAF, 0x00}},
      {"window_open", "read_window_open", "", {0x0C, 0x60, 0x01, 0x0E}},
  };
  for (const Retired &c : retired) {
    const std::string sentence = std::string("heating_control function '") + c.old_name +
                                 "' is deprecated and stops working after June 2027; use '" + c.new_name + "'";
    const ActionRun run = run_action(c.old_name, c.value);
    EXPECT_TRUE(run.result.success) << c.old_name;
    EXPECT_EQ(run.payload, c.payload) << c.old_name;
    EXPECT_EQ(run.frames_sent, 1u) << c.old_name;
    EXPECT_NE(run.result.message.find(sentence), std::string::npos) << c.old_name << ": " << run.result.message;
    EXPECT_EQ(run_action(c.new_name, c.value).payload, c.payload) << "the new name sends the same frame";
    EXPECT_EQ(run_action(c.new_name, c.value).result.message.find("deprecated"), std::string::npos)
        << "a current name carries no notice";
  }
}

TEST(HeatingControlPin, ARetiredNameCarriesTheNoticeOnEveryOutcomeAfterTheLookup) {
  const std::string notice_start = "heating_control function 'set_temperature' is deprecated";
  const ActionRun refused_value = run_action("set_temperature", "99");
  EXPECT_FALSE(refused_value.result.success);
  EXPECT_EQ(refused_value.result.message.rfind(std::string(OUT_OF_RANGE) + "; " + notice_start, 0), 0u)
      << refused_value.result.message;
  EXPECT_EQ(refused_value.frames_sent, 0u);
  const ActionRun not_climate = run_action("set_temperature", "21", Rig::SHUTTER);
  EXPECT_NE(not_climate.result.message.find("device is not a climate device; " + notice_start), std::string::npos)
      << not_climate.result.message;
  // An unknown function has no replacement to name.
  EXPECT_EQ(run_action("set_temprature", "21").result.message, "unknown heating function 'set_temprature'");
  // Names are matched case-insensitively, retired ones too.
  EXPECT_NE(run_action("SET_TEMPERATURE", "21").result.message.find(notice_start), std::string::npos);
}

TEST(HeatingControlPin, AnUnknownFunctionIsNamedAsTypedAndSendsNothing) {
  // Registers the component writes or reads elsewhere are not functions of the action.
  for (const char *name : {"",
                           "make_coffee",
                           "set_window",
                           "night_light",
                           "night_light_brightness",
                           "towel_mode",
                           "temporary_state",
                           "occupancy_detection",
                           "room_temperature",
                           "regulator_state",
                           "max_setpoint",
                           "working_rate",
                           "energy_total",
                           "set_comfort_setpoint2",
                           "set_",
                           "power",
                           "comfort_setpoint",
                           "read_comfort_setpoint",
                           "set_window_open",
                           "set_paired_devices",
                           "read_room_temperature",
                           "probe_programme_record"}) {
    const ActionRun run = run_action(name, "1");
    EXPECT_FALSE(run.result.success) << name;
    EXPECT_EQ(run.result.message, std::string("unknown heating function '") + name + "'") << name;
    EXPECT_EQ(run.frames_sent, 0u) << name;
  }
  EXPECT_EQ(run_action("  SET_FOO ", "1").result.message, "unknown heating function 'SET_FOO'")
      << "the name is echoed trimmed, in the case it was typed";
}

TEST(HeatingControlPin, MessagesComeInTheOrderOfTheChecks) {
  // The function and the value are judged before the device is looked at.
  EXPECT_EQ(run_action("make_coffee", "1", Rig::SHUTTER).result.message, "unknown heating function 'make_coffee'");
  EXPECT_EQ(run_action("set_comfort_setpoint", "warm", Rig::SHUTTER).result.message, NOT_A_NUMBER);
  EXPECT_EQ(run_action("set_comfort_setpoint", "99", Rig::LEVELS).result.message, OUT_OF_RANGE);
  EXPECT_EQ(run_action("set_operating_mode", "sideways", Rig::SHUTTER).result.message, MODE_MESSAGE);
  EXPECT_EQ(run_action("set_presence", "maybe", Rig::LEVELS).result.message, PRESENCE_MESSAGE);
  EXPECT_EQ(run_action("set_open_window_detection", "ajar", Rig::SHUTTER).result.message, DETECTION_MESSAGE);
  // Then the device: not a climate device, then commanded with levels.
  for (const char *function : {"read_paired_devices", "set_comfort_setpoint", "set_operating_mode", "read_window_open",
                               "set_derogated_setpoint"}) {
    const char *value = std::string(function) == "set_operating_mode" ? "auto" : "21";
    const ActionRun shutter = run_action(function, value, Rig::SHUTTER);
    EXPECT_EQ(shutter.result.message, "device is not a climate device") << function;
    EXPECT_EQ(shutter.frames_sent, 0u) << function;
    const ActionRun levels = run_action(function, value, Rig::LEVELS);
    EXPECT_EQ(levels.result.message, "device is commanded with heating levels, not private registers") << function;
    EXPECT_EQ(levels.frames_sent, 0u) << function;
  }
}

TEST(HeatingControlPin, AnOverrideIsWrittenOnARadiatorAndATowelDryerAndZeroCancelsIt) {
  for (const Rig rig : {Rig::RADIATOR, Rig::TOWEL_DRYER}) {
    const ActionRun set = run_action("set_derogated_setpoint", "17.5", rig);
    EXPECT_TRUE(set.result.success);
    EXPECT_EQ(set.payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x1D, 0xAF, 0x00}));
    const ActionRun cancel = run_action("set_derogated_setpoint", "0", rig);
    EXPECT_TRUE(cancel.result.success);
    EXPECT_EQ(cancel.payload, (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x1D, 0x00, 0x00}));
  }
}

TEST(HeatingControlPin, AnUnansweredRequestIsReportedAsNotAcknowledged) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::set_kind(*component.get_device("ABC123"), DeviceType::ELECTRICAL_HEATER, 1);
  const auto set = component.management_actions_.heating_control("ABC123", "set_comfort_setpoint", "21.0");
  EXPECT_FALSE(set.success);
  EXPECT_EQ(set.message, "device did not acknowledge the comfort_setpoint command");
  const auto read = component.management_actions_.heating_control("ABC123", "read_window_open", "");
  EXPECT_FALSE(read.success);
  EXPECT_EQ(read.message, "device did not acknowledge the window_open command");
  const auto retired = component.management_actions_.heating_control("ABC123", "set_temperature", "21.0");
  EXPECT_FALSE(retired.success);
  EXPECT_EQ(retired.message,
            "device did not acknowledge the comfort_setpoint command; heating_control function 'set_temperature' is "
            "deprecated and stops working after June 2027; use 'set_comfort_setpoint'");
}

// === Writes the action reads back (ADR 0170) ===

namespace {

constexpr uint8_t GET = 0x60;  ///< A register read, and the echo of one.
constexpr uint8_t SET = 0x61;  ///< A register write, and the echo of one.

/// A heater's answer to one register request: `0C <direction> 01 <register>` and the value bytes.
std::vector<uint8_t> register_reply(uint8_t direction, uint8_t register_low, const std::vector<uint8_t> &value = {}) {
  std::vector<uint8_t> reply = {0x0C, direction, 0x01, register_low};
  reply.insert(reply.end(), value.begin(), value.end());
  return reply;
}

/// What one run of the action did, every frame it sent included.
struct VerifiedRun {
  ManagementActionResult result;
  std::vector<std::vector<uint8_t>> payloads;  ///< The data of every frame sent, in order.
};

/// One frame the heater answers a request with.
struct HeaterAnswer {
  uint8_t cmd;                ///< CMD_WRITE_PRIVATE_ACK, or CMD_ERROR_RESP for a refusal.
  std::vector<uint8_t> data;  ///< The frame's data.
};

/// The acknowledgement of a register request.
HeaterAnswer acknowledged(const std::vector<uint8_t> &reply) { return {CMD_WRITE_PRIVATE_ACK, reply}; }

/// A refusal of the request, with its result code.
HeaterAnswer refused_with(uint8_t result_code) { return {CMD_ERROR_RESP, {result_code}}; }

/// Run the action on a rig; the heater answers the requests with `answers`, one each, in order, then falls silent.
VerifiedRun run_with_answers(const std::string &function, const std::string &value,
                             const std::vector<HeaterAnswer> &answers, Rig rig = Rig::RADIATOR) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  IoDevice *dev = component.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  switch (rig) {
    case Rig::RADIATOR:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1);
      break;
    case Rig::TOWEL_DRYER:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
      break;
    case Rig::LEVELS:
      test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 0);
      break;
    case Rig::SHUTTER:
      test::set_kind(*dev, DeviceType::ROLLER_SHUTTER);
      break;
  }
  for (const HeaterAnswer &answer : answers) {
    radio.queue_rx(
        frame_to_packet(test::make_device_reply(component.node_id_, answer.cmd, answer.data, test::DEVICE_ABC123_ID)));
  }
  VerifiedRun run;
  run.result = component.management_actions_.heating_control("ABC123", function, value);
  for (const auto &tx : radio.get_sent_data()) {
    IoFrame sent{};
    EXPECT_TRUE(parse(tx.data(), static_cast<uint8_t>(tx.size()), sent));
    EXPECT_EQ(sent.cmd, CMD_WRITE_PRIVATE);
    run.payloads.emplace_back(sent.data, sent.data + sent.data_len);
  }
  return run;
}

/// Run the action on a rig; the heater acknowledges the requests with `replies`, one each, in order, then falls silent.
VerifiedRun run_with_replies(const std::string &function, const std::string &value,
                             const std::vector<std::vector<uint8_t>> &replies, Rig rig = Rig::RADIATOR) {
  std::vector<HeaterAnswer> answers;
  answers.reserve(replies.size());
  for (const std::vector<uint8_t> &reply : replies)
    answers.push_back(acknowledged(reply));
  return run_with_answers(function, value, answers, rig);
}

constexpr uint8_t ECO_SETBACK_REGISTER = 0x04;
constexpr const char *SETBACK_MESSAGE = "setback must be between 2.0 and 9.0 in steps of 0.5";

/// The model name register and the name a Divali H reports in it.
constexpr uint8_t MODEL_NAME_REGISTER = 0x19;
const std::vector<uint8_t> DIVALI_H = {'D', 'i', 'v', 'a', 'l', 'i', ' ', 'H'};

/// The register a day's record is written to (ADR 0171) and read from, the day as the read's parameter (ADR 0172).
constexpr uint8_t RECORD_REGISTER = 0x1E;
/// The parameter of a read of Thursday, and of Monday.
const std::vector<uint8_t> THU = {0x03};
const std::vector<uint8_t> MON = {0x00};

/// Thursday with no comfort period.
const std::vector<uint8_t> THU_EMPTY_RECORD = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
/// Thursday 07:00-08:00 (half hours 14 to 16): the record the vendor app was seen writing to a Divali H (ADR 0172).
const std::vector<uint8_t> THU_MORNING_RECORD = {0x03, 0x0E, 0x10, 0x00, 0x00, 0x00, 0x00};

/// Monday with no comfort period, then Monday 06:30-08:00 (half hours 13 to 16).
const std::vector<uint8_t> MONDAY_EMPTY_RECORD = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const std::vector<uint8_t> MONDAY_MORNING_RECORD = {0x00, 0x0D, 0x10, 0x00, 0x00, 0x00, 0x00};

}  // namespace

TEST(HeatingControlPin, TheEcoSetbackIsWrittenThenReadBackAndOnlyThenReportedDone) {
  const VerifiedRun run = run_with_replies("set_eco_setback", "2.5",
                                           {register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}),
                                            register_reply(GET, ECO_SETBACK_REGISTER, {0x19, 0x00})});
  EXPECT_TRUE(run.result.success) << run.result.message;
  EXPECT_TRUE(run.result.verified) << "the value was read back";
  EXPECT_EQ(run.result.message, "heating eco_setback 2.5 written and read back");
  ASSERT_EQ(run.payloads.size(), 2u);
  EXPECT_EQ(run.payloads[0], register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}));
  EXPECT_EQ(run.payloads[1], register_reply(GET, ECO_SETBACK_REGISTER));
}

TEST(HeatingControlPin, AnEcoSetbackReadBackWithAnotherValueIsWrittenAgainAndTheWritesAreCounted) {
  const VerifiedRun again = run_with_replies(
      "set_eco_setback", "2.5",
      {register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}), register_reply(GET, ECO_SETBACK_REGISTER, {0x14, 0x00}),
       register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}),
       register_reply(GET, ECO_SETBACK_REGISTER, {0x19, 0x00})});
  EXPECT_TRUE(again.result.success) << again.result.message;
  EXPECT_EQ(again.result.message, "heating eco_setback 2.5 written and read back after 2 writes");
  EXPECT_EQ(again.payloads.size(), 4u);

  std::vector<std::vector<uint8_t>> never;
  for (int attempt = 0; attempt < 3; attempt++) {
    never.push_back(register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}));
    never.push_back(register_reply(GET, ECO_SETBACK_REGISTER, {0x14, 0x00}));
  }
  const VerifiedRun failed = run_with_replies("set_eco_setback", "2.5", never);
  EXPECT_FALSE(failed.result.success);
  EXPECT_FALSE(failed.result.verified);
  EXPECT_EQ(failed.result.message, "the read-back shows 2.0 instead of 2.5 (3 writes)");
  EXPECT_EQ(failed.payloads.size(), 6u) << "three writes, each read back, and no fourth";
}

TEST(HeatingControlPin, ACopyOfTheWritesAcknowledgementIsNoReadBack) {
  // A late copy of the acknowledgement carries the written value without showing the radiator kept it.
  std::vector<std::vector<uint8_t>> copies;
  for (int attempt = 0; attempt < 3; attempt++) {
    copies.push_back(register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}));
    copies.push_back(register_reply(SET, ECO_SETBACK_REGISTER, {0x19, 0x00}));
  }
  const VerifiedRun run = run_with_replies("set_eco_setback", "2.5", copies);
  EXPECT_FALSE(run.result.success);
  EXPECT_FALSE(run.result.verified);
  EXPECT_EQ(run.result.message, "the eco_setback write was acknowledged but its read-back got no value (3 writes)");
}

TEST(HeatingControlPin, AnEcoSetbackOffTheHalfStepsOrOutsideTwoToNineIsRefusedAndNothingIsSent) {
  for (const char *value : {"1.5", "9.5", "2.3", "2.25", "0", "-2", "20"}) {
    const VerifiedRun run = run_with_replies("set_eco_setback", value, {});
    EXPECT_FALSE(run.result.success) << value;
    EXPECT_EQ(run.result.message, SETBACK_MESSAGE) << value;
    EXPECT_TRUE(run.payloads.empty()) << value;
  }
  const VerifiedRun words = run_with_replies("set_eco_setback", "lots", {});
  EXPECT_EQ(words.result.message, "setback must be a number in degrees Celsius");
  EXPECT_TRUE(words.payloads.empty());
}

TEST(HeatingControlPin, AProgrammeDayIsWrittenAsItsRecordTo011EAndReadBackThereByItsDay) {
  const VerifiedRun run = run_with_replies(
      "set_programme_day", "thu 07:00-08:00",
      {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H), register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD),
       register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD),
       register_reply(GET, RECORD_REGISTER, THU_MORNING_RECORD)});
  EXPECT_TRUE(run.result.success) << run.result.message;
  EXPECT_TRUE(run.result.verified);
  EXPECT_EQ(run.result.message, "programme thu 07:00-08:00 written and read back: [03 0E 10 00 00 00 00]");
  ASSERT_EQ(run.payloads.size(), 4u);
  EXPECT_EQ(run.payloads[0], register_reply(GET, MODEL_NAME_REGISTER)) << "the model is read first";
  EXPECT_EQ(run.payloads[1], register_reply(GET, RECORD_REGISTER, THU)) << "then the day, named in the read";
  EXPECT_EQ(run.payloads[2], register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD)) << "the record alone";
  EXPECT_EQ(run.payloads[3], register_reply(GET, RECORD_REGISTER, THU)) << "the day is read back the same way";
}

TEST(HeatingControlPin, AProgrammeDayIsSentAsTheFunctionNameIsTypedInAnyCase) {
  const VerifiedRun run = run_with_replies(
      "  Set_Programme_Day ", "THU 07:00-08:00",
      {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H), register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD),
       register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD),
       register_reply(GET, RECORD_REGISTER, THU_MORNING_RECORD)});
  EXPECT_TRUE(run.result.success) << run.result.message;
}

TEST(HeatingControlPin, MondayIsReadWithItsOwnDayAsTheParameter) {
  // A read of 0x011E without a parameter answers a day the hub does not choose; Monday is named like any other day.
  const VerifiedRun run = run_with_replies(
      "set_programme_day", "mon 06:30-08:00",
      {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H), register_reply(GET, RECORD_REGISTER, MONDAY_EMPTY_RECORD),
       register_reply(SET, RECORD_REGISTER, MONDAY_MORNING_RECORD),
       register_reply(GET, RECORD_REGISTER, MONDAY_MORNING_RECORD)});
  EXPECT_TRUE(run.result.success) << run.result.message;
  EXPECT_EQ(run.result.message, "programme mon 06:30-08:00 written and read back: [00 0D 10 00 00 00 00]");
  ASSERT_EQ(run.payloads.size(), 4u);
  EXPECT_EQ(run.payloads[1], register_reply(GET, RECORD_REGISTER, MON));
  EXPECT_EQ(run.payloads[2], register_reply(SET, RECORD_REGISTER, MONDAY_MORNING_RECORD));
  EXPECT_EQ(run.payloads[3], register_reply(GET, RECORD_REGISTER, MON));
}

TEST(HeatingControlPin, AProgrammeDayThatNeverReadsBackFailsAfterThreeWrites) {
  std::vector<std::vector<uint8_t>> replies = {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H),
                                               register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD)};
  for (int attempt = 0; attempt < 3; attempt++) {
    replies.push_back(register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD));
    replies.push_back(register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD));
  }
  const VerifiedRun run = run_with_replies("set_programme_day", "thu 07:00-08:00", replies);
  EXPECT_FALSE(run.result.success);
  EXPECT_FALSE(run.result.verified);
  EXPECT_EQ(run.result.message, "the read-back of 0x011E shows [03 00 00 00 00 00 00] instead of the record "
                                "[03 0E 10 00 00 00 00] (3 writes)");
  EXPECT_EQ(run.payloads.size(), 8u) << "the model, the day, then three writes each read back";
}

TEST(HeatingControlPin, AReadBackOfAnotherDayNeverCountsAsTheDayWritten) {
  // The same periods under Friday's day byte: the comfort hours match, the day does not.
  const std::vector<uint8_t> friday_morning = {0x04, 0x0E, 0x10, 0x00, 0x00, 0x00, 0x00};
  std::vector<std::vector<uint8_t>> replies = {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H),
                                               register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD)};
  for (int attempt = 0; attempt < 3; attempt++) {
    replies.push_back(register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD));
    replies.push_back(register_reply(GET, RECORD_REGISTER, friday_morning));
  }
  const VerifiedRun run = run_with_replies("set_programme_day", "thu 07:00-08:00", replies);
  EXPECT_FALSE(run.result.success);
  EXPECT_FALSE(run.result.verified);
}

TEST(HeatingControlPin, ABadProgrammeDayIsRefusedBeforeAnyFrameIsSent) {
  struct Case {
    const char *value;
    const char *message;
  };
  for (const Case &c : {
           Case{"", "the value must start with a day: mon, tue, wed, thu, fri, sat or sun"},
           Case{"thursday 07:00-08:00", "the value must start with a day: mon, tue, wed, thu, fri, sat or sun"},
           Case{"thu 07:15-08:00", "a time must be on the hour or the half hour, from 00:00 to 24:00"},
           Case{"thu 24:00-24:00", "a time must be on the hour or the half hour, from 00:00 to 24:00"},
           Case{"thu 08:00-07:00", "a comfort period must end after it starts"},
           Case{"thu 07:00", "a comfort period must read HH:MM-HH:MM"},
           Case{"thu 06:00-07:00 08:00-09:00 10:00-11:00 12:00-13:00", "a day holds at most 3 comfort periods"},
           Case{"thu 06:00-08:00 07:00-09:00",
                "comfort periods must not overlap or touch; write touching periods as one"},
       }) {
    const VerifiedRun run = run_with_replies("set_programme_day", c.value, {}, Rig::SHUTTER);
    EXPECT_FALSE(run.result.success) << c.value;
    EXPECT_EQ(run.result.message, c.message) << c.value;
    EXPECT_TRUE(run.payloads.empty()) << c.value;
  }
}

TEST(HeatingControlPin, AProgrammeDayOnAnotherKindOfDeviceIsRefusedAndNothingIsSent) {
  struct Case {
    Rig rig;
    const char *message;
  };
  for (const Case &c : {
           Case{Rig::SHUTTER, "device is not a climate device"},
           Case{Rig::LEVELS, "device is commanded with heating levels, not private registers"},
           Case{Rig::TOWEL_DRYER, "a towel dryer keeps its programme in another layout; nothing was written"},
       }) {
    const VerifiedRun run = run_with_replies("set_programme_day", "thu 07:00-08:00", {}, c.rig);
    EXPECT_FALSE(run.result.success) << c.message;
    EXPECT_EQ(run.result.message, c.message);
    EXPECT_TRUE(run.payloads.empty()) << c.message;
  }
}

TEST(HeatingControlPin, AProgrammeIsWrittenOnADivaliOnlyAndAnotherModelIsReadNeverWritten) {
  const std::vector<uint8_t> adelis = {'A', 'D', 'E', 'L', 'I', 'S', ' ', '2', ' ', 'D', 'I', 'G', 'I', 'T'};
  const VerifiedRun run =
      run_with_replies("set_programme_day", "thu 07:00-08:00", {register_reply(GET, MODEL_NAME_REGISTER, adelis)});
  EXPECT_FALSE(run.result.success);
  EXPECT_EQ(run.result.message,
            "the programme layout is known on an Atlantic Divali only, and the device reports model \"ADELIS 2 "
            "DIGIT\"; nothing was written");
  ASSERT_EQ(run.payloads.size(), 1u) << "only the read of the model";
  EXPECT_EQ(run.payloads[0], register_reply(GET, MODEL_NAME_REGISTER));
}

TEST(HeatingControlPin, AProgrammeReadThatIsNotTheDaysRecordMeansNothingIsWritten) {
  // Six bytes where a record holds seven, then a record of Friday where Thursday was asked for.
  const std::vector<uint8_t> short_value(THU_EMPTY_RECORD.begin(), THU_EMPTY_RECORD.end() - 1);
  std::vector<uint8_t> other_day = THU_EMPTY_RECORD;
  other_day[0] = 0x04;
  struct Case {
    std::vector<uint8_t> value;
    const char *message;
  };
  for (const Case &c : {
           Case{short_value, "the programme read for thu holds 6 bytes instead of 7: not the Divali layout; nothing "
                             "was written"},
           Case{other_day, "the programme read for thu answers another day's record: not the Divali layout; nothing "
                           "was written"},
       }) {
    const VerifiedRun run = run_with_replies(
        "set_programme_day", "thu 07:00-08:00",
        {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H), register_reply(GET, RECORD_REGISTER, c.value)});
    EXPECT_FALSE(run.result.success);
    EXPECT_EQ(run.result.message, c.message);
    EXPECT_EQ(run.payloads.size(), 2u) << "the model and the day are read; nothing is written";
  }
}

TEST(HeatingControlPin, AProgrammeWriteTheDeviceRefusesIsReportedWithItsCodeAndNotSentAgain) {
  const VerifiedRun run = run_with_answers(
      "set_programme_day", "thu 07:00-08:00",
      {acknowledged(register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H)),
       acknowledged(register_reply(GET, RECORD_REGISTER, THU_EMPTY_RECORD)), refused_with(RESULT_COMMAND_REJECTED)});
  EXPECT_FALSE(run.result.success);
  EXPECT_FALSE(run.result.verified);
  EXPECT_EQ(run.result.message, "the device refused the programme write (result 0x80 COMMAND_REJECTED)");
  ASSERT_EQ(run.payloads.size(), 3u) << "the model, the day, then one write: a refusal is not sent again";
  EXPECT_EQ(run.payloads[2], register_reply(SET, RECORD_REGISTER, THU_MORNING_RECORD));
}

// === The whole programme read, nothing written (ADR 0173) ===

namespace {

constexpr uint8_t COMFORT_SETPOINT_REGISTER = 0x03;

/// A week of Monday 06:30-08:00 and Sunday 10:00-11:00, the other days empty.
std::vector<std::vector<uint8_t>> week_records() {
  std::vector<std::vector<uint8_t>> records;
  for (uint8_t day = 0; day < 7; day++)
    records.push_back({day, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  records[0] = MONDAY_MORNING_RECORD;
  records[6] = {0x06, 0x14, 0x16, 0x00, 0x00, 0x00, 0x00};
  return records;
}

/// The answers to a whole read: the model, the seven days, an eco setback of 3.0 K and a comfort setpoint of 20.0 °C.
std::vector<std::vector<uint8_t>> whole_read_replies() {
  std::vector<std::vector<uint8_t>> replies = {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H)};
  for (const std::vector<uint8_t> &record : week_records())
    replies.push_back(register_reply(GET, RECORD_REGISTER, record));
  replies.push_back(register_reply(GET, ECO_SETBACK_REGISTER, {0x1E, 0x00}));
  replies.push_back(register_reply(GET, COMFORT_SETPOINT_REGISTER, {0xC8, 0x00}));
  return replies;
}

/// True when no frame of the run writes a register.
bool writes_nothing(const VerifiedRun &run) {
  for (const std::vector<uint8_t> &payload : run.payloads) {
    if (payload.size() > 1 && payload[1] == SET)
      return false;
  }
  return true;
}

}  // namespace

TEST(HeatingControlPin, TheProgrammeIsReadDayByDayThenTheSetbackAndTheComfortSetpointAndNothingIsWritten) {
  const VerifiedRun run = run_with_replies("read_programme", "", whole_read_replies());
  EXPECT_TRUE(run.result.success) << run.result.message;
  EXPECT_FALSE(run.result.verified) << "a read writes nothing to verify";
  EXPECT_EQ(run.result.message, "programme read: mon 06:30-08:00; tue; wed; thu; fri; sat; sun 10:00-11:00; "
                                "eco_setback 3.0; comfort_setpoint 20.0");
  EXPECT_EQ(run.result.programme,
            R"({"mon":["06:30-08:00"],"tue":[],"wed":[],"thu":[],"fri":[],"sat":[],"sun":["10:00-11:00"],)"
            R"("eco_setback":3.0,"comfort_setpoint":20.0})");
  ASSERT_EQ(run.payloads.size(), 10u) << "the model, seven days, the setback and the comfort setpoint";
  EXPECT_EQ(run.payloads[0], register_reply(GET, MODEL_NAME_REGISTER)) << "the model is read first";
  for (uint8_t day = 0; day < 7; day++)
    EXPECT_EQ(run.payloads[1 + day], register_reply(GET, RECORD_REGISTER, {day})) << "each day named in its read";
  EXPECT_EQ(run.payloads[8], register_reply(GET, ECO_SETBACK_REGISTER));
  EXPECT_EQ(run.payloads[9], register_reply(GET, COMFORT_SETPOINT_REGISTER));
  EXPECT_TRUE(writes_nothing(run));
}

TEST(HeatingControlPin, AProgrammeReadIgnoresItsValueAndTakesTheFunctionNameInAnyCase) {
  const VerifiedRun run = run_with_replies("  Read_Programme ", "anything", whole_read_replies());
  EXPECT_TRUE(run.result.success) << run.result.message;
  EXPECT_FALSE(run.result.programme.empty());
}

TEST(HeatingControlPin, AProgrammeReadStopsAtTheFirstSilentReadAndNamesIt) {
  std::vector<std::vector<uint8_t>> replies = {register_reply(GET, MODEL_NAME_REGISTER, DIVALI_H)};
  const std::vector<std::vector<uint8_t>> records = week_records();
  replies.push_back(register_reply(GET, RECORD_REGISTER, records[0]));
  replies.push_back(register_reply(GET, RECORD_REGISTER, records[1]));
  const VerifiedRun silent_day = run_with_replies("read_programme", "", replies);
  EXPECT_FALSE(silent_day.result.success);
  EXPECT_EQ(silent_day.result.message, "device did not answer the read of wed's programme");
  EXPECT_TRUE(silent_day.result.programme.empty()) << "a partial programme is never reported";
  EXPECT_TRUE(writes_nothing(silent_day));

  std::vector<std::vector<uint8_t>> no_setback = whole_read_replies();
  no_setback.resize(8);
  const VerifiedRun silent_setback = run_with_replies("read_programme", "", no_setback);
  EXPECT_FALSE(silent_setback.result.success);
  EXPECT_EQ(silent_setback.result.message, "the read of eco_setback got no value");
  EXPECT_TRUE(silent_setback.result.programme.empty());

  std::vector<std::vector<uint8_t>> no_comfort = whole_read_replies();
  no_comfort.resize(9);
  const VerifiedRun silent_comfort = run_with_replies("read_programme", "", no_comfort);
  EXPECT_FALSE(silent_comfort.result.success);
  EXPECT_EQ(silent_comfort.result.message, "the read of comfort_setpoint got no value");
}

TEST(HeatingControlPin, AProgrammeReadAnsweredWithAnotherDaysRecordStopsThereWithNoProgramme) {
  std::vector<std::vector<uint8_t>> replies = whole_read_replies();
  replies[2] = register_reply(GET, RECORD_REGISTER, {0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  const VerifiedRun run = run_with_replies("read_programme", "", replies);
  EXPECT_FALSE(run.result.success);
  EXPECT_EQ(run.result.message, "the programme read for tue answers another day's record: not the Divali layout");
  EXPECT_TRUE(run.result.programme.empty());
  EXPECT_EQ(run.payloads.size(), 3u) << "the read stops at the record that is not Tuesday's";
}

TEST(HeatingControlPin, AProgrammeReadOnAnotherDeviceOrModelIsRefusedAndNothingIsRead) {
  struct Case {
    Rig rig;
    const char *message;
  };
  for (const Case &c : {
           Case{Rig::SHUTTER, "device is not a climate device"},
           Case{Rig::LEVELS, "device is commanded with heating levels, not private registers"},
           Case{Rig::TOWEL_DRYER, "a towel dryer keeps its programme in another layout; nothing was read"},
       }) {
    const VerifiedRun run = run_with_replies("read_programme", "", {}, c.rig);
    EXPECT_FALSE(run.result.success) << c.message;
    EXPECT_EQ(run.result.message, c.message);
    EXPECT_TRUE(run.payloads.empty()) << c.message;
  }

  const std::vector<uint8_t> adelis = {'A', 'D', 'E', 'L', 'I', 'S', ' ', '2', ' ', 'D', 'I', 'G', 'I', 'T'};
  const VerifiedRun other_model =
      run_with_replies("read_programme", "", {register_reply(GET, MODEL_NAME_REGISTER, adelis)});
  EXPECT_FALSE(other_model.result.success);
  EXPECT_EQ(other_model.result.message,
            "the programme layout is known on an Atlantic Divali only, and the device reports model \"ADELIS 2 "
            "DIGIT\"; nothing was read");
  EXPECT_EQ(other_model.payloads.size(), 1u) << "only the read of the model";
}

TEST(HeatingControlPin, CancellingAnOverrideOnARadiatorRunningItsProgrammeRefreshesTemperatureInForceAtOnce) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  IoDevice *dev = component.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1);
  test::store_reading(*dev, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::PROG));
  test::store_reading(*dev, DeviceReading::TEMPERATURE_IN_FORCE, 22.0F);

  radio.queue_rx(frame_to_packet(test::make_device_reply(
      component.node_id_, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x61, 0x01, 0x1D, 0x00, 0x00}, test::DEVICE_ABC123_ID)));
  radio.queue_rx(frame_to_packet(test::make_device_reply(
      component.node_id_, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x60, 0x01, 0x2A, 0xBE, 0x00}, test::DEVICE_ABC123_ID)));

  const ManagementActionResult result =
      component.management_actions_.heating_control("ABC123", "set_derogated_setpoint", "0");

  EXPECT_TRUE(result.success) << result.message;
  ASSERT_EQ(radio.get_sent_data().size(), 2u) << "the write of 0x011D=0, then an immediate read of 0x012A";
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::TEMPERATURE_IN_FORCE), 19.0F);
}
