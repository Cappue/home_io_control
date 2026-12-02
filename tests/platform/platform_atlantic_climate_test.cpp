/// @file platform_atlantic_climate_test.cpp
/// @brief Behavioural tests for IOHomeAtlanticClimate (`atlantic_controls: true`) and its companion entities.

#include "platform_atlantic_climate.h"
#include "hub_port_doubles.h"
#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace esphome::climate;

namespace {

class MockAtlanticHub : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  void store_register(const std::string &device_id, DeviceRegister fn, float value) {
    IoDevice *dev = this->registry_.get(device_id);
    ASSERT_NE(dev, nullptr);
    test::store_reading(*dev, fn, value);
    this->registry_.notify(device_id);
  }

  void accept_all_steps(uint32_t ticket = 0) {
    const uint32_t resolved = ticket != 0 ? ticket : static_cast<uint32_t>(this->heater_writes.size());
    ASSERT_GT(resolved, 0U);
    const auto &req = this->heater_writes.at(resolved - 1);
    std::vector<HeaterWriteStepResult> results(req.steps.size(), HeaterWriteStepResult::ACCEPTED);
    this->finish_heater_write(results, resolved);
  }
};

struct AtlanticRadiatorRig {
  MockAtlanticHub hub;
  IOHomeAtlanticClimate climate;
  IOHomeAtlanticPowerSwitch power_switch{&climate};
  IOHomeAtlanticModeSelect mode_select{&climate};
  IOHomeAtlanticPresetSelect preset_select{&climate};
  IOHomeAtlanticComfortNumber comfort_number{&climate};

  void bind_setpoint_radiator(const std::string &id = "ABC123", float default_comfort_c = 19.0F) {
    climate.set_parent(&hub);
    climate.set_device_id(id);
    climate.set_device_type(DeviceType::ELECTRICAL_HEATER);
    climate.set_subtype(1);
    climate.set_device_model(DeviceModel::HEATER_WITH_LIGHT);
    climate.set_push_sub_node_id("ABC122");
    climate.set_default_comfort_temperature(default_comfort_c);
    climate.set_power_switch(&power_switch);
    climate.set_mode_select(&mode_select);
    climate.set_preset_select(&preset_select);
    climate.set_comfort_number(&comfort_number);
  }

  void bind_pilot_wire(const std::string &id = "DEF456") {
    climate.set_parent(&hub);
    climate.set_device_id(id);
    climate.set_device_type(DeviceType::ELECTRICAL_HEATER);
    climate.set_subtype(0);
    climate.set_device_model(DeviceModel::PILOT_WIRE_INTERFACE);
    climate.set_power_switch(&power_switch);
    climate.set_preset_select(&preset_select);
  }

  void toggle_power(bool on) { static_cast<esphome::switch_::Switch &>(power_switch).write_state(on); }
  void select_mode(const std::string &opt) { static_cast<esphome::select::Select &>(mode_select).control(opt); }
  void select_preset(const std::string &opt) { static_cast<esphome::select::Select &>(preset_select).control(opt); }
  void change_comfort(float val_c) { static_cast<esphome::number::Number &>(comfort_number).control(val_c); }
};

}  // namespace

TEST(PlatformAtlanticClimate, SetupRegistersSixPresetsForSetpointRadiatorAndFiveForPilotWire) {
  esphome::test_preferences::wipe();

  AtlanticRadiatorRig radiator;
  radiator.bind_setpoint_radiator("ABC123", 20.5F);
  radiator.climate.setup();

  EXPECT_FALSE(radiator.climate.is_failed());
  EXPECT_EQ(radiator.climate.get_supported_custom_presets(),
            (std::vector<std::string>{"Confort+", "Confort", "Confort-1", "Confort-2", "Éco", "Hors-gel"}));
  EXPECT_FLOAT_EQ(radiator.comfort_number.state, 20.5F);
  EXPECT_EQ(radiator.mode_select.get_state(), "Basic");
  EXPECT_EQ(radiator.preset_select.get_state(), "Confort");
  EXPECT_EQ(radiator.hub.registry_.resolve_push_heater("ABC122"), "ABC123");

  AtlanticRadiatorRig pilot_wire;
  pilot_wire.bind_pilot_wire("DEF456");
  pilot_wire.climate.setup();

  EXPECT_FALSE(pilot_wire.climate.is_failed());
  EXPECT_EQ(pilot_wire.climate.get_supported_custom_presets(),
            (std::vector<std::string>{"Confort", "Confort-1", "Confort-2", "Éco", "Hors-gel"}));
  EXPECT_TRUE(pilot_wire.power_switch.get_state());
  EXPECT_EQ(pilot_wire.preset_select.get_state(), "Confort");
}

TEST(PlatformAtlanticClimate, PresetAndComfortChangesQueueRegisterWritesAndSurvivePowerCut) {
  esphome::test_preferences::wipe();

  {
    AtlanticRadiatorRig rig;
    rig.bind_setpoint_radiator("ABC123", 19.0F);
    rig.climate.setup();

    rig.hub.store_register("ABC123", DeviceRegister::OPERATING_MODE, static_cast<float>(HeatingMode::MANUAL));
    rig.hub.store_register("ABC123", DeviceRegister::COMFORT_SETPOINT, 19.0F);

    rig.change_comfort(20.5F);
    ASSERT_EQ(rig.hub.heater_writes.size(), 1U);
    EXPECT_EQ(std::get<DeviceRegister>(rig.hub.heater_writes.back().steps.at(0).target),
              DeviceRegister::COMFORT_SETPOINT);
    EXPECT_FLOAT_EQ(rig.hub.heater_writes.back().steps.at(0).value, 20.5F);
    rig.hub.accept_all_steps();

    rig.select_preset("Éco");
    ASSERT_EQ(rig.hub.heater_writes.size(), 2U);
    ASSERT_EQ(rig.hub.heater_writes.back().steps.size(), 2U);
    EXPECT_FLOAT_EQ(rig.hub.heater_writes.back().steps.at(0).value, 17.5F);
    EXPECT_FLOAT_EQ(rig.hub.heater_writes.back().steps.at(1).value, static_cast<float>(HeatingMode::MANUAL));
    rig.hub.accept_all_steps();
  }

  // Drop any staged-but-unsynced writes: persist_state_() must have called global_preferences->sync().
  esphome::test_preferences::simulate_reboot();

  AtlanticRadiatorRig rebooted;
  rebooted.bind_setpoint_radiator("ABC123", 19.0F);
  rebooted.climate.setup();
  EXPECT_FLOAT_EQ(rebooted.comfort_number.state, 20.5F);
  EXPECT_EQ(rebooted.preset_select.get_state(), "Éco");
  EXPECT_EQ(rebooted.mode_select.get_state(), "Basic");
}

TEST(PlatformAtlanticClimate, PhysicalTransitionFromBasicHorsGelToProgResyncsComfortSetpoint) {
  esphome::test_preferences::wipe();

  AtlanticRadiatorRig rig;
  rig.bind_setpoint_radiator("ABC123", 20.0F);
  rig.climate.setup();

  rig.hub.store_register("ABC123", DeviceRegister::OPERATING_MODE, static_cast<float>(HeatingMode::MANUAL));
  rig.hub.store_register("ABC123", DeviceRegister::COMFORT_SETPOINT, 20.0F);

  // User selects Hors-gel (7 C) in Basic mode from Home Assistant.
  rig.select_preset("Hors-gel");
  ASSERT_EQ(rig.hub.heater_writes.size(), 1U);
  EXPECT_FLOAT_EQ(rig.hub.heater_writes.back().steps.at(0).value, 7.0F);
  rig.hub.store_register("ABC123", DeviceRegister::COMFORT_SETPOINT, 7.0F);
  rig.hub.accept_all_steps();

  // Later, someone switches the radiator physically on its keypad from Basic (MANUAL) to Prog while 0x0103 is still 7 C.
  rig.hub.store_register("ABC123", DeviceRegister::OPERATING_MODE, static_cast<float>(HeatingMode::PROG));

  ASSERT_EQ(rig.hub.heater_writes.size(), 2U) << "must resynchronise COMFORT_SETPOINT to comfort_c_ (20.0 C)";
  ASSERT_EQ(rig.hub.heater_writes.back().steps.size(), 1U);
  EXPECT_EQ(std::get<DeviceRegister>(rig.hub.heater_writes.back().steps.at(0).target),
            DeviceRegister::COMFORT_SETPOINT);
  EXPECT_FLOAT_EQ(rig.hub.heater_writes.back().steps.at(0).value, 20.0F);
  EXPECT_EQ(rig.mode_select.get_state(), "Prog");
  EXPECT_EQ(rig.climate.mode, CLIMATE_MODE_AUTO);
}

TEST(PlatformAtlanticClimate, UnacknowledgedWriteReconcilesBackToObservedDeviceStateOnDone) {
  esphome::test_preferences::wipe();

  AtlanticRadiatorRig rig;
  rig.bind_setpoint_radiator("ABC123", 19.0F);
  rig.climate.setup();

  rig.hub.store_register("ABC123", DeviceRegister::OPERATING_MODE, static_cast<float>(HeatingMode::MANUAL));
  rig.hub.store_register("ABC123", DeviceRegister::COMFORT_SETPOINT, 19.0F);

  rig.toggle_power(false);
  ASSERT_EQ(rig.hub.heater_writes.size(), 1U);
  EXPECT_EQ(rig.climate.mode, CLIMATE_MODE_OFF);

  // Radio write fails (heater stayed in MANUAL at 19.0 C); DONE must reconcile UI back to the device record.
  rig.hub.finish_heater_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_TRUE(rig.power_switch.get_state());
  EXPECT_EQ(rig.climate.mode, CLIMATE_MODE_HEAT);
}

TEST(PlatformAtlanticClimate, PilotWirePresetAndPowerQueueProfileStepsAndRejectConfortPlus) {
  esphome::test_preferences::wipe();

  AtlanticRadiatorRig rig;
  rig.bind_pilot_wire("DEF456");
  rig.climate.setup();

  rig.select_preset("Confort-2");
  ASSERT_EQ(rig.hub.heater_writes.size(), 1U);
  const auto &step = std::get<HeatingWriteRequest>(rig.hub.heater_writes.back().steps.at(0).target);
  EXPECT_EQ(step.kind, HeatingWriteKind::PRESET);
  EXPECT_EQ(step.preset, HeatingPresetId::CUSTOM);
  EXPECT_STREQ(step.custom_name, "Comfort -2");

  rig.toggle_power(false);
  ASSERT_EQ(rig.hub.heater_writes.size(), 2U);
  const auto &off_step = std::get<HeatingWriteRequest>(rig.hub.heater_writes.back().steps.at(0).target);
  EXPECT_EQ(off_step.kind, HeatingWriteKind::MODE);
  EXPECT_EQ(off_step.hvac, HeatingHvacMode::OFF);
  EXPECT_EQ(rig.climate.mode, CLIMATE_MODE_OFF);
}
