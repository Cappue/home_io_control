#pragma once

/// @file proto_atlantic_controls.h
/// @brief Pure preset/mode math and NVS state validation for Atlantic radiator comfort controls.
/// @ingroup hioc_protocol

#include "proto_heating.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace esphome {
namespace home_io_control {

inline constexpr float ATLANTIC_MIN_TEMP_C = HEATING_TEMP_MIN_C;  ///< 7.0 C frost-protection floor.
inline constexpr float ATLANTIC_MAX_TEMP_C = HEATING_TEMP_MAX_C;  ///< 28.0 C ceiling.
inline constexpr float ATLANTIC_DEFAULT_COMFORT_C = 19.0F;
inline constexpr float ATLANTIC_FROST_PROTECTION_C = 7.0F;
inline constexpr float ATLANTIC_TEMP_MATCH_TOLERANCE_C = 0.15F;
inline constexpr uint8_t ATLANTIC_PREF_MAGIC = 0xA5;

/// User-facing operating modes exposed by the `Mode` select on adjustable-setpoint Atlantic radiators (52/1).
/// Power on/off is carried separately by the dedicated `Marche / Arrêt` switch.
enum class AtlanticUserMode : uint8_t {
  BASIC = 0,  ///< Direct manual regulation driven by Home Assistant (HeatingMode::MANUAL).
  PROG = 1,   ///< Heater's internal weekly schedule (HeatingMode::PROG).
  AUTO = 2,   ///< Heater's internal self-learning mode (HeatingMode::AUTO).
};

/// User-facing heating presets derived from each radiator's own comfort temperature.
enum class AtlanticPreset : uint8_t {
  CONFORT_PLUS = 0,     ///< Comfort + 1 C
  CONFORT = 1,          ///< Radiator's reference comfort temperature
  CONFORT_MINUS_1 = 2,  ///< Comfort - 1 C
  CONFORT_MINUS_2 = 3,  ///< Comfort - 2 C
  ECO = 4,              ///< Comfort - 3 C
  HORS_GEL = 5,         ///< Fixed 7 C frost protection
};

/// Per-radiator state persisted in ESP32 NVS flash (compact 8-byte POD with no implicit padding).
struct AtlanticPersistedState {
  float comfort_c{ATLANTIC_DEFAULT_COMFORT_C};
  uint8_t user_mode{static_cast<uint8_t>(AtlanticUserMode::BASIC)};
  uint8_t preset{static_cast<uint8_t>(AtlanticPreset::CONFORT)};
  uint8_t power_on{1};
  uint8_t magic{0};
};
static_assert(sizeof(AtlanticPersistedState) == 8, "AtlanticPersistedState must remain packed in 8 bytes");

inline constexpr std::array<const char *, 3> ATLANTIC_MODE_NAMES = {
    "Basic",
    "Prog",
    "Auto",
};

inline constexpr std::array<const char *, 6> ATLANTIC_PRESET_NAMES = {
    "Confort+",
    "Confort",
    "Confort-1",
    "Confort-2",
    "Éco",
    "Hors-gel",
};

/// 6-order pilot-wire interfaces have no Comfort+ wire order; they expose the five pilot-wire presets.
inline constexpr std::array<const char *, 5> ATLANTIC_PILOT_WIRE_PRESET_NAMES = {
    "Confort",
    "Confort-1",
    "Confort-2",
    "Éco",
    "Hors-gel",
};

[[nodiscard]] constexpr const char *atlantic_user_mode_name(AtlanticUserMode mode) {
  const auto idx = static_cast<size_t>(mode);
  return idx < ATLANTIC_MODE_NAMES.size() ? ATLANTIC_MODE_NAMES[idx] : ATLANTIC_MODE_NAMES[0];
}

[[nodiscard]] inline std::optional<AtlanticUserMode> parse_atlantic_user_mode(std::string_view name) {
  for (size_t i = 0; i < ATLANTIC_MODE_NAMES.size(); i++) {
    if (name == ATLANTIC_MODE_NAMES[i])
      return static_cast<AtlanticUserMode>(i);
  }
  return std::nullopt;
}

[[nodiscard]] constexpr HeatingMode atlantic_user_mode_to_wire(AtlanticUserMode mode) {
  switch (mode) {
    case AtlanticUserMode::BASIC:
      return HeatingMode::MANUAL;
    case AtlanticUserMode::PROG:
      return HeatingMode::PROG;
    case AtlanticUserMode::AUTO:
      return HeatingMode::AUTO;
  }
  return HeatingMode::MANUAL;
}

/// Map a wire OPERATING_MODE (0x0100) to AtlanticUserMode; returns nullopt for OFF so the last active mode stays kept.
[[nodiscard]] constexpr std::optional<AtlanticUserMode> wire_to_atlantic_user_mode(HeatingMode wire_mode) {
  switch (wire_mode) {
    case HeatingMode::MANUAL:
    case HeatingMode::EXTERNAL_SETPOINT:
      return AtlanticUserMode::BASIC;
    case HeatingMode::PROG:
      return AtlanticUserMode::PROG;
    case HeatingMode::AUTO:
      return AtlanticUserMode::AUTO;
    case HeatingMode::OFF:
      return std::nullopt;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr const char *atlantic_preset_name(AtlanticPreset preset) {
  const auto idx = static_cast<size_t>(preset);
  return idx < ATLANTIC_PRESET_NAMES.size() ? ATLANTIC_PRESET_NAMES[idx] : ATLANTIC_PRESET_NAMES[1];
}

[[nodiscard]] inline std::optional<AtlanticPreset> parse_atlantic_preset(std::string_view name) {
  for (size_t i = 0; i < ATLANTIC_PRESET_NAMES.size(); i++) {
    if (name == ATLANTIC_PRESET_NAMES[i])
      return static_cast<AtlanticPreset>(i);
  }
  return std::nullopt;
}

/// Snap to the nearest 0.5 C step and clamp within [min_c, max_c].
[[nodiscard]] inline float snap_and_clamp_atlantic_temp(float temp_c, float min_c = ATLANTIC_MIN_TEMP_C,
                                                        float max_c = ATLANTIC_MAX_TEMP_C) {
  if (!std::isfinite(temp_c))
    return ATLANTIC_DEFAULT_COMFORT_C;
  const float lo = std::isfinite(min_c) ? min_c : ATLANTIC_MIN_TEMP_C;
  const float hi = (std::isfinite(max_c) && max_c >= lo) ? max_c : ATLANTIC_MAX_TEMP_C;
  const float snapped = std::round(temp_c * 2.0F) * 0.5F;
  return std::clamp(snapped, lo, hi);
}

/// Compute the target temperature for @p preset from the radiator's own @p comfort_c:
/// - Confort+  = Comfort + 1 C
/// - Confort   = Comfort
/// - Confort-1 = Comfort - 1 C
/// - Confort-2 = Comfort - 2 C
/// - Éco       = Comfort - 3 C
/// - Hors-gel  = 7 C
[[nodiscard]] inline float compute_atlantic_preset_target_c(AtlanticPreset preset, float comfort_c,
                                                            float max_c = ATLANTIC_MAX_TEMP_C) {
  const float base_c = snap_and_clamp_atlantic_temp(comfort_c, ATLANTIC_MIN_TEMP_C, max_c);
  switch (preset) {
    case AtlanticPreset::CONFORT_PLUS:
      return snap_and_clamp_atlantic_temp(base_c + 1.0F, ATLANTIC_MIN_TEMP_C, max_c);
    case AtlanticPreset::CONFORT:
      return base_c;
    case AtlanticPreset::CONFORT_MINUS_1:
      return snap_and_clamp_atlantic_temp(base_c - 1.0F, ATLANTIC_MIN_TEMP_C, max_c);
    case AtlanticPreset::CONFORT_MINUS_2:
      return snap_and_clamp_atlantic_temp(base_c - 2.0F, ATLANTIC_MIN_TEMP_C, max_c);
    case AtlanticPreset::ECO:
      return snap_and_clamp_atlantic_temp(base_c - 3.0F, ATLANTIC_MIN_TEMP_C, max_c);
    case AtlanticPreset::HORS_GEL:
      return ATLANTIC_FROST_PROTECTION_C;
  }
  return base_c;
}

/// Match a reported manual setpoint back to an AtlanticPreset, keeping @p current_preset on ties (e.g. Comfort=10 C).
[[nodiscard]] inline std::optional<AtlanticPreset> match_atlantic_preset_for_target(
    float target_c, float comfort_c, AtlanticPreset current_preset, float max_c = ATLANTIC_MAX_TEMP_C) {
  if (!std::isfinite(target_c))
    return std::nullopt;
  if (std::fabs(target_c - compute_atlantic_preset_target_c(current_preset, comfort_c, max_c)) <=
      ATLANTIC_TEMP_MATCH_TOLERANCE_C) {
    return current_preset;
  }
  static constexpr std::array<AtlanticPreset, 6> SEARCH_ORDER = {
      AtlanticPreset::HORS_GEL,        AtlanticPreset::CONFORT,         AtlanticPreset::CONFORT_PLUS,
      AtlanticPreset::CONFORT_MINUS_1, AtlanticPreset::CONFORT_MINUS_2, AtlanticPreset::ECO,
  };
  for (const AtlanticPreset candidate : SEARCH_ORDER) {
    if (std::fabs(target_c - compute_atlantic_preset_target_c(candidate, comfort_c, max_c)) <=
        ATLANTIC_TEMP_MATCH_TOLERANCE_C) {
      return candidate;
    }
  }
  return std::nullopt;
}

/// Defensively validate a blob loaded from NVS before trusting any of its fields.
[[nodiscard]] inline bool validate_atlantic_persisted_state(const AtlanticPersistedState &raw, bool is_pilot_wire) {
  if (raw.magic != ATLANTIC_PREF_MAGIC)
    return false;
  if (!std::isfinite(raw.comfort_c) || raw.comfort_c < ATLANTIC_MIN_TEMP_C || raw.comfort_c > ATLANTIC_MAX_TEMP_C)
    return false;
  if (raw.user_mode > static_cast<uint8_t>(AtlanticUserMode::AUTO))
    return false;
  if (raw.preset > static_cast<uint8_t>(AtlanticPreset::HORS_GEL))
    return false;
  if (is_pilot_wire && raw.preset == static_cast<uint8_t>(AtlanticPreset::CONFORT_PLUS))
    return false;
  return raw.power_on <= 1U;
}

/// Deterministic 32-bit FNV-1a preference key isolating each radiator's NVS slot.
[[nodiscard]] constexpr uint32_t atlantic_preference_key(std::string_view tag, std::string_view device_id) {
  uint32_t hash = 2166136261UL;
  for (const char ch : tag) {
    hash ^= static_cast<uint8_t>(ch);
    hash *= 16777619UL;
  }
  for (const char ch : device_id) {
    hash ^= static_cast<uint8_t>(ch);
    hash *= 16777619UL;
  }
  return hash;
}

}  // namespace home_io_control
}  // namespace esphome
