/// @file platform_atlantic_climate.cpp
/// @brief Implementation of IOHomeAtlanticClimate and its companion entities.
/// @ingroup hioc_platforms

#include "platform_atlantic_climate.h"

#include "esphome/core/log.h"
#include "proto_device_kinds.h"
#include "proto_device_readings.h"
#include "proto_device_types.h"
#include "status_poll_policy.h"

#include <cmath>
#include <cstring>

namespace esphome {
namespace home_io_control {

namespace {

static const char *const TAG = "home_io_control.atlantic_climate";
constexpr float CLIMATE_STEP_C = 0.5F;
constexpr float FIRST_BOOT_COMFORT_FLOOR_C = 15.0F;

bool same_float_or_nan(float a, float b) {
  if (std::isnan(a) && std::isnan(b))
    return true;
  if (std::isnan(a) != std::isnan(b))
    return false;
  return std::fabs(a - b) < 0.01F;
}

climate::ClimateAction to_esphome_action(HeatingAction action) {
  switch (action) {
    case HeatingAction::HEATING:
      return climate::CLIMATE_ACTION_HEATING;
    case HeatingAction::IDLE:
      return climate::CLIMATE_ACTION_IDLE;
    case HeatingAction::OFF:
      break;
  }
  return climate::CLIMATE_ACTION_OFF;
}

const char *find_profile_custom_preset(const HeatingProfile &profile, const char *wanted) {
  for (const auto &entry : profile.presets) {
    if (entry.id == HeatingPresetId::CUSTOM && entry.custom_name != nullptr &&
        std::strcmp(entry.custom_name, wanted) == 0) {
      return entry.custom_name;
    }
  }
  return nullptr;
}

}  // namespace

void IOHomeAtlanticPowerSwitch::write_state(bool state) {
  if (this->parent_ != nullptr)
    this->parent_->handle_power_toggle(state);
}

void IOHomeAtlanticModeSelect::control(const std::string &value) {
  if (this->parent_ != nullptr)
    this->parent_->handle_mode_select(value);
}

void IOHomeAtlanticPresetSelect::control(const std::string &value) {
  if (this->parent_ != nullptr)
    this->parent_->handle_preset_select(value);
}

void IOHomeAtlanticComfortNumber::control(float value) {
  if (this->parent_ != nullptr)
    this->parent_->handle_comfort_change(value);
}

bool IOHomeAtlanticClimate::is_pilot_wire_() const {
  return this->device_type_ == DeviceType::ELECTRICAL_HEATER && this->subtype_ == 0;
}

float IOHomeAtlanticClimate::max_target_c_() const {
  const float max_c = this->card_.max_target_c;
  return (std::isfinite(max_c) && max_c >= ATLANTIC_MIN_TEMP_C) ? max_c : ATLANTIC_MAX_TEMP_C;
}

void IOHomeAtlanticClimate::load_persisted_state_() {
  this->pref_ = global_preferences->make_preference<AtlanticPersistedState>(
      atlantic_preference_key("atlantic_ux_v1:", this->device_id_));

  AtlanticPersistedState loaded{};
  if (this->pref_.load(&loaded) && validate_atlantic_persisted_state(loaded, this->is_pilot_wire_())) {
    this->comfort_c_ = snap_and_clamp_atlantic_temp(loaded.comfort_c);
    this->user_mode_ = static_cast<AtlanticUserMode>(loaded.user_mode);
    this->preset_ = static_cast<AtlanticPreset>(loaded.preset);
    this->power_on_ = (loaded.power_on != 0U);
    this->has_persisted_state_ = true;
    return;
  }

  this->comfort_c_ = snap_and_clamp_atlantic_temp(this->default_comfort_c_);
  this->user_mode_ = AtlanticUserMode::BASIC;
  this->preset_ = AtlanticPreset::CONFORT;
  this->power_on_ = true;
  this->has_persisted_state_ = false;
}

void IOHomeAtlanticClimate::persist_state_() {
  AtlanticPersistedState state{};
  state.comfort_c = snap_and_clamp_atlantic_temp(this->comfort_c_, ATLANTIC_MIN_TEMP_C, ATLANTIC_MAX_TEMP_C);
  state.user_mode = static_cast<uint8_t>(this->user_mode_);
  state.preset = static_cast<uint8_t>(this->preset_);
  state.power_on = this->power_on_ ? 1U : 0U;
  state.magic = ATLANTIC_PREF_MAGIC;
  if (this->pref_.save(&state))
    global_preferences->sync();
}

void IOHomeAtlanticClimate::setup() {
  if (this->reject_undrivable_kind_(TAG, device_supports_climate_control(this->device_type_, this->subtype_),
                                    "which has no heating profile, so this climate entity cannot drive it")) {
    this->mark_failed();
    return;
  }

  this->load_persisted_state_();

  this->register_device_binding_(this, DeviceCapabilityClass::CLIMATE,
                                 [this](const IoDevice &dev) { this->on_atlantic_device_update_(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_atlantic_write_report_(report); });

  if (this->has_range_)
    this->heating_port_->set_device_temperature_range(this->device_id_, this->range_min_c_, this->range_max_c_);

  for (const DeviceReading reading : this->device_readings_)
    this->heating_port_->enable_device_reading(this->device_id_, reading);

  if (this->sync_clock_)
    this->heating_port_->enable_clock_sync(this->device_id_);

  if (const HeatingProfile *profile = this->profile_(); profile != nullptr)
    this->card_ = initial_heating_card(*profile, this->range_min_c_, this->range_max_c_);

  this->custom_presets_.clear();
  if (this->is_pilot_wire_()) {
    for (const char *name : ATLANTIC_PILOT_WIRE_PRESET_NAMES)
      this->custom_presets_.push_back(name);
    this->power_known_ = true;
  } else {
    for (const char *name : ATLANTIC_PRESET_NAMES)
      this->custom_presets_.push_back(name);
  }
  this->set_supported_custom_presets(this->custom_presets_);

  this->publish_companions_();
  if (this->is_pilot_wire_())
    this->publish_climate_if_changed_();
}

climate::ClimateTraits IOHomeAtlanticClimate::traits() {
  climate::ClimateTraits traits;
  const HeatingProfile *profile = this->profile_();
  if (profile == nullptr) {
    traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
    return traits;
  }

  traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
  traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);

  if (!this->is_pilot_wire_()) {
    traits.add_supported_mode(climate::CLIMATE_MODE_AUTO);
    if (profile->features.current_temperature)
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
    if (profile->features.action)
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_ACTION);
    if (profile->features.target_temperature) {
      traits.set_visual_min_temperature(ATLANTIC_MIN_TEMP_C);
      traits.set_visual_max_temperature(this->max_target_c_());
      traits.set_visual_target_temperature_step(CLIMATE_STEP_C);
    }
  }
  return traits;
}

void IOHomeAtlanticClimate::queue_setpoint_radiator_active_state_() {
  if (this->heating_port_ == nullptr)
    return;
  const float max_c = this->max_target_c_();
  const float setpoint_c = (this->user_mode_ == AtlanticUserMode::BASIC)
                               ? compute_atlantic_preset_target_c(this->preset_, this->comfort_c_, max_c)
                               : snap_and_clamp_atlantic_temp(this->comfort_c_, ATLANTIC_MIN_TEMP_C, max_c);
  const auto wire_mode = static_cast<float>(atlantic_user_mode_to_wire(this->user_mode_));

  HeaterWriteRequest req{this->device_id_, {}};
  req.steps.push_back({.target = DeviceRegister::COMFORT_SETPOINT, .value = setpoint_c, .read_back = true});
  req.steps.push_back({.target = DeviceRegister::OPERATING_MODE, .value = wire_mode, .read_back = true});
  this->writes_.queue(*this->heating_port_, req);

  this->card_.target_c = setpoint_c;
}

void IOHomeAtlanticClimate::queue_pilot_wire_preset_(AtlanticPreset preset) {
  const HeatingProfile *profile = this->profile_();
  if (this->heating_port_ == nullptr || profile == nullptr)
    return;

  HeatingWriteRequest step{};
  step.kind = HeatingWriteKind::PRESET;
  switch (preset) {
    case AtlanticPreset::CONFORT:
    case AtlanticPreset::CONFORT_PLUS:
      step.preset = HeatingPresetId::COMFORT;
      break;
    case AtlanticPreset::CONFORT_MINUS_1:
      step.preset = HeatingPresetId::CUSTOM;
      step.custom_name = find_profile_custom_preset(*profile, "Comfort -1");
      break;
    case AtlanticPreset::CONFORT_MINUS_2:
      step.preset = HeatingPresetId::CUSTOM;
      step.custom_name = find_profile_custom_preset(*profile, "Comfort -2");
      break;
    case AtlanticPreset::ECO:
      step.preset = HeatingPresetId::ECO;
      break;
    case AtlanticPreset::HORS_GEL:
      step.preset = HeatingPresetId::AWAY;
      break;
  }
  if (step.preset == HeatingPresetId::CUSTOM && step.custom_name == nullptr)
    return;

  HeaterWriteRequest req{this->device_id_, {{.target = step}}};
  this->writes_.queue(*this->heating_port_, req);
}

void IOHomeAtlanticClimate::handle_power_toggle(bool on) {
  if (this->heating_port_ == nullptr)
    return;
  this->power_on_ = on;
  this->power_known_ = true;
  this->has_persisted_state_ = true;
  this->persist_state_();

  if (this->is_pilot_wire_()) {
    if (!on) {
      HeatingWriteRequest off_step{.kind = HeatingWriteKind::MODE, .hvac = HeatingHvacMode::OFF};
      this->writes_.queue(*this->heating_port_, {this->device_id_, {{.target = off_step}}});
    } else {
      this->queue_pilot_wire_preset_(this->preset_);
    }
  } else {
    if (!on) {
      HeaterWriteRequest req{
          this->device_id_,
          {{.target = DeviceRegister::OPERATING_MODE,
            .value = static_cast<float>(HeatingMode::OFF),
            .read_back = true}},
      };
      this->writes_.queue(*this->heating_port_, req);
      this->card_.action = HeatingAction::OFF;
    } else {
      this->queue_setpoint_radiator_active_state_();
    }
  }

  this->publish_companions_();
  this->publish_climate_if_changed_();
}

void IOHomeAtlanticClimate::handle_mode_select(const std::string &mode_name) {
  if (this->is_pilot_wire_())
    return;
  const std::optional<AtlanticUserMode> parsed = parse_atlantic_user_mode(mode_name);
  if (!parsed.has_value()) {
    ESP_LOGW(TAG, "Device %s: ignoring unknown mode '%s'", this->device_id_.c_str(), mode_name.c_str());
    this->last_pub_mode_.reset();
    this->publish_companions_();
    return;
  }

  this->user_mode_ = *parsed;
  this->has_persisted_state_ = true;
  this->persist_state_();

  if (!this->power_known_ || this->power_on_) {
    this->power_on_ = true;
    this->power_known_ = true;
    this->queue_setpoint_radiator_active_state_();
  }

  this->publish_companions_();
  this->publish_climate_if_changed_();
}

void IOHomeAtlanticClimate::handle_preset_select(const std::string &preset_name) {
  const std::optional<AtlanticPreset> parsed = parse_atlantic_preset(preset_name);
  if (!parsed.has_value() || (this->is_pilot_wire_() && *parsed == AtlanticPreset::CONFORT_PLUS)) {
    ESP_LOGW(TAG, "Device %s: ignoring unsupported preset '%s'", this->device_id_.c_str(), preset_name.c_str());
    this->last_pub_preset_.reset();
    this->publish_companions_();
    return;
  }

  this->preset_ = *parsed;
  this->has_persisted_state_ = true;

  if (this->is_pilot_wire_()) {
    this->persist_state_();
    if (this->power_on_)
      this->queue_pilot_wire_preset_(this->preset_);
  } else {
    this->user_mode_ = AtlanticUserMode::BASIC;
    this->persist_state_();
    if (!this->power_known_ || this->power_on_) {
      this->power_on_ = true;
      this->power_known_ = true;
      this->queue_setpoint_radiator_active_state_();
    } else {
      this->card_.target_c = compute_atlantic_preset_target_c(this->preset_, this->comfort_c_, this->max_target_c_());
    }
  }

  this->publish_companions_();
  this->publish_climate_if_changed_();
}

void IOHomeAtlanticClimate::handle_comfort_change(float comfort_c) {
  if (this->is_pilot_wire_())
    return;
  const float max_c = this->max_target_c_();
  this->comfort_c_ = snap_and_clamp_atlantic_temp(comfort_c, ATLANTIC_MIN_TEMP_C, max_c);
  this->has_persisted_state_ = true;
  this->persist_state_();

  if (this->power_known_ && this->power_on_ && this->heating_port_ != nullptr) {
    if (this->user_mode_ == AtlanticUserMode::BASIC) {
      const float new_target_c = compute_atlantic_preset_target_c(this->preset_, this->comfort_c_, max_c);
      this->card_.target_c = new_target_c;
      if (this->preset_ != AtlanticPreset::HORS_GEL) {
        HeaterWriteRequest req{
            this->device_id_,
            {{.target = DeviceRegister::COMFORT_SETPOINT, .value = new_target_c, .read_back = true}},
        };
        this->writes_.queue(*this->heating_port_, req);
      }
    } else {
      HeaterWriteRequest req{
          this->device_id_,
          {{.target = DeviceRegister::COMFORT_SETPOINT, .value = this->comfort_c_, .read_back = true}},
      };
      this->writes_.queue(*this->heating_port_, req);
    }
  } else if (this->user_mode_ == AtlanticUserMode::BASIC) {
    this->card_.target_c = compute_atlantic_preset_target_c(this->preset_, this->comfort_c_, max_c);
  }

  this->publish_companions_();
  this->publish_climate_if_changed_();
}

void IOHomeAtlanticClimate::control(const climate::ClimateCall &call) {
  if (const auto &mode_opt = call.get_mode(); mode_opt.has_value() && *mode_opt == climate::CLIMATE_MODE_OFF) {
    this->handle_power_toggle(false);
    return;
  }

  if (call.has_custom_preset()) {
    const std::string preset_str = std::string(call.get_custom_preset());
    if (!this->power_on_) {
      this->power_on_ = true;
      this->power_known_ = true;
    }
    this->handle_preset_select(preset_str);
    return;
  }

  if (const auto &target_opt = call.get_target_temperature(); target_opt.has_value() && !this->is_pilot_wire_()) {
    const float max_c = this->max_target_c_();
    const float target_c = snap_and_clamp_atlantic_temp(*target_opt, ATLANTIC_MIN_TEMP_C, max_c);
    this->power_on_ = true;
    this->power_known_ = true;
    this->user_mode_ = AtlanticUserMode::BASIC;
    if (const auto matched = match_atlantic_preset_for_target(target_c, this->comfort_c_, this->preset_, max_c))
      this->preset_ = *matched;
    this->has_persisted_state_ = true;
    this->persist_state_();

    if (this->heating_port_ != nullptr) {
      HeaterWriteRequest req{this->device_id_, {}};
      req.steps.push_back({.target = DeviceRegister::COMFORT_SETPOINT, .value = target_c, .read_back = true});
      req.steps.push_back(
          {.target = DeviceRegister::OPERATING_MODE, .value = static_cast<float>(HeatingMode::MANUAL), .read_back = true});
      this->writes_.queue(*this->heating_port_, req);
    }
    this->card_.target_c = target_c;
    this->publish_companions_();
    this->publish_climate_if_changed_();
    return;
  }

  if (const auto &mode_opt = call.get_mode(); mode_opt.has_value()) {
    if (*mode_opt == climate::CLIMATE_MODE_HEAT) {
      if (this->is_pilot_wire_()) {
        this->handle_power_toggle(true);
      } else {
        this->power_on_ = true;
        this->power_known_ = true;
        this->handle_mode_select("Basic");
      }
    } else if (*mode_opt == climate::CLIMATE_MODE_AUTO && !this->is_pilot_wire_()) {
      this->power_on_ = true;
      this->power_known_ = true;
      const char *auto_choice = (this->user_mode_ == AtlanticUserMode::PROG) ? "Prog" : "Auto";
      this->handle_mode_select(auto_choice);
    }
  }
}

void IOHomeAtlanticClimate::on_atlantic_device_update_(const IoDevice &dev) {
  if (this->is_pilot_wire_())
    return;
  if (const HeatingProfile *profile = find_heating_profile(dev); profile != nullptr)
    this->card_ = reduce_heating_card(*profile, dev, this->card_);

  if (this->writes_.waiting()) {
    this->publish_climate_if_changed_();
    return;
  }

  this->apply_observed_device_(dev);
}

void IOHomeAtlanticClimate::apply_observed_device_(const IoDevice &dev) {
  bool state_dirty_for_nvs = false;
  const AtlanticUserMode prev_user_mode = this->user_mode_;
  bool transitioned_from_basic_to_schedule = false;

  const int raw_mode = reading_wire(dev, DeviceReading::MODE);
  if (raw_mode >= 0 && raw_mode <= static_cast<int>(HeatingMode::OFF)) {
    const auto wire_mode = static_cast<HeatingMode>(raw_mode);
    const bool observed_on = (wire_mode != HeatingMode::OFF);
    if (!this->power_known_ || this->power_on_ != observed_on) {
      this->power_on_ = observed_on;
      this->power_known_ = true;
      state_dirty_for_nvs = true;
    }
    if (const auto mapped = wire_to_atlantic_user_mode(wire_mode); mapped.has_value() && *mapped != this->user_mode_) {
      transitioned_from_basic_to_schedule =
          (prev_user_mode == AtlanticUserMode::BASIC &&
           (*mapped == AtlanticUserMode::PROG || *mapped == AtlanticUserMode::AUTO));
      this->user_mode_ = *mapped;
      state_dirty_for_nvs = true;
    }
  }

  const std::optional<float> setpoint_opt = reading_value(dev, DeviceReading::SETPOINT);
  if (setpoint_opt.has_value() && std::isfinite(*setpoint_opt)) {
    if (!this->has_persisted_state_) {
      if (*setpoint_opt >= FIRST_BOOT_COMFORT_FLOOR_C && *setpoint_opt <= ATLANTIC_MAX_TEMP_C)
        this->comfort_c_ = snap_and_clamp_atlantic_temp(*setpoint_opt, ATLANTIC_MIN_TEMP_C, this->max_target_c_());
      this->has_persisted_state_ = true;
      state_dirty_for_nvs = true;
    }

    if (this->power_on_ && this->user_mode_ == AtlanticUserMode::BASIC) {
      if (const auto matched =
              match_atlantic_preset_for_target(*setpoint_opt, this->comfort_c_, this->preset_, this->max_target_c_());
          matched.has_value() && *matched != this->preset_) {
        this->preset_ = *matched;
        state_dirty_for_nvs = true;
      }
    } else if (transitioned_from_basic_to_schedule && this->power_on_ && this->heating_port_ != nullptr &&
               !this->writes_.waiting()) {
      const float expected_comfort_c =
          snap_and_clamp_atlantic_temp(this->comfort_c_, ATLANTIC_MIN_TEMP_C, this->max_target_c_());
      if (std::fabs(*setpoint_opt - expected_comfort_c) > ATLANTIC_TEMP_MATCH_TOLERANCE_C) {
        HeaterWriteRequest req{
            this->device_id_,
            {{.target = DeviceRegister::COMFORT_SETPOINT, .value = expected_comfort_c, .read_back = true}},
        };
        this->writes_.queue(*this->heating_port_, req);
      }
    }
  }

  if (state_dirty_for_nvs && this->has_persisted_state_)
    this->persist_state_();

  this->publish_companions_();
  this->publish_climate_if_changed_();
}

void IOHomeAtlanticClimate::on_atlantic_write_report_(const HeaterWriteReport &report) {
  if (report.kind == HeaterWriteReportKind::STEP && report.result != HeaterWriteStepResult::ACCEPTED) {
    ESP_LOGW(TAG, "Device %s: register write was not acknowledged", this->device_id_.c_str());
    return;
  }
  if (report.kind == HeaterWriteReportKind::DONE && !this->writes_.waiting() && !this->is_pilot_wire_() &&
      this->device_port_ != nullptr) {
    if (const IoDevice *dev = this->device_port_->get_device(this->device_id_); dev != nullptr) {
      if (const HeatingProfile *profile = find_heating_profile(*dev); profile != nullptr)
        this->card_ = reduce_heating_card(*profile, *dev, this->card_);
      this->apply_observed_device_(*dev);
    }
  }
}

void IOHomeAtlanticClimate::publish_companions_() {
  if (this->power_switch_ != nullptr && this->power_known_) {
    if (!this->last_pub_power_.has_value() || *this->last_pub_power_ != this->power_on_) {
      this->last_pub_power_ = this->power_on_;
      this->power_switch_->publish_state(this->power_on_);
    }
  }

  if (this->mode_select_ != nullptr && !this->is_pilot_wire_()) {
    if (!this->last_pub_mode_.has_value() || *this->last_pub_mode_ != this->user_mode_) {
      this->last_pub_mode_ = this->user_mode_;
      this->mode_select_->publish_state(atlantic_user_mode_name(this->user_mode_));
    }
  }

  if (this->preset_select_ != nullptr) {
    if (!this->last_pub_preset_.has_value() || *this->last_pub_preset_ != this->preset_) {
      this->last_pub_preset_ = this->preset_;
      this->preset_select_->publish_state(atlantic_preset_name(this->preset_));
    }
  }

  if (this->comfort_number_ != nullptr && !this->is_pilot_wire_()) {
    if (!same_float_or_nan(this->last_pub_comfort_c_, this->comfort_c_)) {
      this->last_pub_comfort_c_ = this->comfort_c_;
      this->comfort_number_->publish_state(this->comfort_c_);
    }
  }
}

void IOHomeAtlanticClimate::publish_climate_if_changed_() {
  climate::ClimateMode wanted_mode = climate::CLIMATE_MODE_OFF;
  if (!this->power_known_ || !this->power_on_) {
    wanted_mode = climate::CLIMATE_MODE_OFF;
  } else if (this->is_pilot_wire_() || this->user_mode_ == AtlanticUserMode::BASIC) {
    wanted_mode = climate::CLIMATE_MODE_HEAT;
  } else {
    wanted_mode = climate::CLIMATE_MODE_AUTO;
  }

  const climate::ClimateAction wanted_action =
      (!this->power_known_ || !this->power_on_) ? climate::CLIMATE_ACTION_OFF : to_esphome_action(this->card_.action);

  const float max_c = this->max_target_c_();
  float wanted_target_c = NAN;
  float wanted_current_c = NAN;
  if (!this->is_pilot_wire_()) {
    wanted_current_c = this->card_.current_c;
    wanted_target_c = std::isfinite(this->card_.target_c)
                          ? this->card_.target_c
                          : compute_atlantic_preset_target_c(this->preset_, this->comfort_c_, max_c);
  }

  const char *wanted_preset = atlantic_preset_name(this->preset_);

  const bool changed = !this->last_climate_mode_.has_value() || *this->last_climate_mode_ != wanted_mode ||
                       (!this->is_pilot_wire_() &&
                        (!this->last_climate_action_.has_value() || *this->last_climate_action_ != wanted_action)) ||
                       !same_float_or_nan(this->last_climate_current_c_, wanted_current_c) ||
                       !same_float_or_nan(this->last_climate_target_c_, wanted_target_c) ||
                       !same_float_or_nan(this->last_climate_max_c_, max_c) ||
                       this->last_climate_preset_ != wanted_preset;

  this->mode = wanted_mode;
  this->action = wanted_action;
  this->current_temperature = wanted_current_c;
  this->target_temperature = wanted_target_c;
  this->preset.reset();
  if (!this->has_custom_preset() || this->get_custom_preset() != wanted_preset)
    this->set_custom_preset_(wanted_preset);

  if (changed) {
    this->last_climate_mode_ = wanted_mode;
    this->last_climate_action_ = wanted_action;
    this->last_climate_current_c_ = wanted_current_c;
    this->last_climate_target_c_ = wanted_target_c;
    this->last_climate_max_c_ = max_c;
    this->last_climate_preset_ = wanted_preset;
    this->publish_state();
  }
}

void IOHomeAtlanticClimate::dump_config() {
  LOG_CLIMATE("", "IO-Homecontrol Atlantic Climate", this);
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  if (!this->push_sub_node_id_.empty())
    ESP_LOGCONFIG(TAG, "  Push Sub-node ID: %s", this->push_sub_node_id_.c_str());
  if (this->is_pilot_wire_()) {
    ESP_LOGCONFIG(TAG, "  Controls: Pilot-wire (Marche/Arrêt + 5 presets)");
  } else {
    ESP_LOGCONFIG(TAG, "  Controls: Atlantic Radiator (Marche/Arrêt + Basic/Prog/Auto + 6 presets, Comfort=%.1f C)",
                  static_cast<double>(this->comfort_c_));
  }
  this->log_poll_interval_config_(TAG, heater_poll_interval_ms);
}

}  // namespace home_io_control
}  // namespace esphome
