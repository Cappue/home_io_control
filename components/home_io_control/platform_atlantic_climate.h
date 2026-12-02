#pragma once

/// @file platform_atlantic_climate.h
/// @brief Coherent Atlantic radiator & pilot-wire climate entity (`atlantic_controls: true`) and its generated
///        per-heater controls (`Marche / Arrêt`, `Mode`, `Réglage`, `Température de confort`).
/// @ingroup hioc_platforms

#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "platform_climate.h"
#include "proto_atlantic_controls.h"

#include <cmath>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {

class IOHomeAtlanticClimate;

/// Per-radiator Marche / Arrêt toggle switch.
class IOHomeAtlanticPowerSwitch : public switch_::Switch, public Component {
 public:
  explicit IOHomeAtlanticPowerSwitch(IOHomeAtlanticClimate *parent) : parent_(parent) {}
  void dump_config() override {}
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void write_state(bool state) override;
  IOHomeAtlanticClimate *parent_{nullptr};
};

/// Per-radiator Mode selector (`Basic`, `Prog`, `Auto`).
class IOHomeAtlanticModeSelect : public select::Select, public Component {
 public:
  explicit IOHomeAtlanticModeSelect(IOHomeAtlanticClimate *parent) : parent_(parent) {}
  void dump_config() override {}
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void control(const std::string &value) override;
  IOHomeAtlanticClimate *parent_{nullptr};
};

/// Per-radiator Réglage selector (`Confort+`, `Confort`, `Confort-1`, `Confort-2`, `Éco`, `Hors-gel`).
class IOHomeAtlanticPresetSelect : public select::Select, public Component {
 public:
  explicit IOHomeAtlanticPresetSelect(IOHomeAtlanticClimate *parent) : parent_(parent) {}
  void dump_config() override {}
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void control(const std::string &value) override;
  IOHomeAtlanticClimate *parent_{nullptr};
};

/// Per-radiator reference comfort temperature number entity persisted in NVS.
class IOHomeAtlanticComfortNumber : public number::Number, public Component {
 public:
  explicit IOHomeAtlanticComfortNumber(IOHomeAtlanticClimate *parent) : parent_(parent) {}
  void dump_config() override {}
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void control(float value) override;
  IOHomeAtlanticClimate *parent_{nullptr};
};

/// Climate entity replacing the raw `Program`/`Auto` custom presets with synchronized per-radiator comfort controls.
class IOHomeAtlanticClimate : public IOHomeClimate {
 public:
  void setup() override;
  void dump_config() override;
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  void set_default_comfort_temperature(float temp_c) {
    this->default_comfort_c_ = snap_and_clamp_atlantic_temp(temp_c);
  }
  void set_power_switch(IOHomeAtlanticPowerSwitch *sw) { this->power_switch_ = sw; }
  void set_mode_select(IOHomeAtlanticModeSelect *sel) { this->mode_select_ = sel; }
  void set_preset_select(IOHomeAtlanticPresetSelect *sel) { this->preset_select_ = sel; }
  void set_comfort_number(IOHomeAtlanticComfortNumber *num) { this->comfort_number_ = num; }

  void handle_power_toggle(bool on);
  void handle_mode_select(const std::string &mode_name);
  void handle_preset_select(const std::string &preset_name);
  void handle_comfort_change(float comfort_c);

 private:
  [[nodiscard]] bool is_pilot_wire_() const;
  [[nodiscard]] float max_target_c_() const;

  void load_persisted_state_();
  void persist_state_();

  void on_atlantic_device_update_(const IoDevice &dev);
  void apply_observed_device_(const IoDevice &dev);
  void on_atlantic_write_report_(const HeaterWriteReport &report);

  void queue_setpoint_radiator_active_state_();
  void queue_pilot_wire_preset_(AtlanticPreset preset);

  void publish_companions_();
  void publish_climate_if_changed_();

  float default_comfort_c_{ATLANTIC_DEFAULT_COMFORT_C};
  float comfort_c_{ATLANTIC_DEFAULT_COMFORT_C};
  AtlanticUserMode user_mode_{AtlanticUserMode::BASIC};
  AtlanticPreset preset_{AtlanticPreset::CONFORT};
  bool power_on_{true};
  bool power_known_{false};
  bool has_persisted_state_{false};

  ESPPreferenceObject pref_{};

  IOHomeAtlanticPowerSwitch *power_switch_{nullptr};
  IOHomeAtlanticModeSelect *mode_select_{nullptr};
  IOHomeAtlanticPresetSelect *preset_select_{nullptr};
  IOHomeAtlanticComfortNumber *comfort_number_{nullptr};

  std::optional<bool> last_pub_power_{};
  std::optional<AtlanticUserMode> last_pub_mode_{};
  std::optional<AtlanticPreset> last_pub_preset_{};
  float last_pub_comfort_c_{NAN};

  std::optional<climate::ClimateMode> last_climate_mode_{};
  std::optional<climate::ClimateAction> last_climate_action_{};
  float last_climate_current_c_{NAN};
  float last_climate_target_c_{NAN};
  float last_climate_max_c_{NAN};
  const char *last_climate_preset_{nullptr};
};

}  // namespace home_io_control
}  // namespace esphome
