#pragma once

/// @file proto_heater_push.h
/// @brief Pure validation, ACK builder and TX rate limiter for 2W heater sub-node push frames (CMD_WRITE_PRIVATE 0x20).
/// @ingroup hioc_protocol
///
/// Luminous Atlantic / Thermor / Sauter radiators expose an auxiliary radio sub-node that pushes local panel and sensor
/// changes (occupancy 0x0110, open-window sensor 0x010E, night-light on/off 0x0144 and brightness 0x0142) as addressed
/// 2W CMD_WRITE_PRIVATE (0x20, `0C 61 01 <reg> <val>`) frames with END=1, expecting an immediate CMD_WRITE_PRIVATE_ACK
/// (0x21, `0C 61`) on the arrival channel.
///
/// Security model (defense-in-depth):
///   1. Opt-in per device: only a registered register-protocol heater that explicitly declares `sub_node_id:` in YAML
///      can ever match a push source.
///   2. Telemetry-only register allowlist: only the four local sensor/light registers above are accepted, gated by the
///      heater's own declared capabilities (`OCCUPANCY`, `WINDOW_COMPANIONS`, `NIGHT_LIGHT`) and exact payload length.
///      Heating modes (`0x0100`), setpoints (`0x0103`), overrides (`0x011D`) and all other registers are strictly
///      refused here and remain governed exclusively by AES-128 authenticated exchanges (ADR 0022).
///   3. Anti-DoS TX guard (`PushAckRateLimiter`): caps outbound 0x21 ACKs per sub-node over a short window and across
///      every sub-node over a long window, so spoofed RF bursts can neither starve the operation queue nor claim an
///      unbounded share of the 868 MHz transmit time, however many sub-nodes are declared.
///   4. Bounded trust (`PushVerifyPollGate`): the first push of a burst arms one authenticated AES-128 read of the
///      heater, and later pushes never move it back, so an unauthenticated value is re-read at most
///      `HEATER_PUSH_VERIFY_POLL_DELAY_MS` after it arrived, even under a continuous spoofed stream. A budget shared
///      by every heater caps how many of those reads pushes can trigger, so a stream spread over all declared
///      sub-nodes cannot turn each spoofed frame into an authenticated exchange on the air.

#include "proto_constants.h"
#include "proto_device_features.h"
#include "proto_frame.h"
#include "proto_heating.h"
#include "proto_private_registers.h"
#include "proto_sizes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>

namespace esphome {
namespace home_io_control {

/// Delay between the first unauthenticated 0x20 push of a burst and the authenticated AES-128 register poll that
/// verifies it: short enough that a spoofed value does not outlive it, long enough for a local multi-register burst to
/// finish undisturbed. PushVerifyPollGate keeps later pushes of the burst from moving the poll back.
inline constexpr uint32_t HEATER_PUSH_VERIFY_POLL_DELAY_MS = 5000;

/// Validated push write extracted from an inbound CMD_WRITE_PRIVATE (0x20) frame.
struct HeaterPushWrite {
  DeviceRegister fn;                     ///< Allowlisted telemetry register.
  std::span<const uint8_t> value_bytes;  ///< Validated value slice inside the source IoFrame.
};

/// @brief Check whether @p fn is on the strict telemetry-only push allowlist for a heater with @p features,
///        and return the exact number of value bytes required on the wire (0 when refused).
[[nodiscard]] inline size_t allowed_heater_push_value_size(DeviceRegister fn, DeviceFeatures features) {
  switch (fn) {
    case DeviceRegister::PRESENCE:
      return has_feature(features, device_feature::OCCUPANCY) ? 1U : 0U;
    case DeviceRegister::WINDOW_OPEN:
      return has_feature(features, device_feature::WINDOW_COMPANIONS) ? 1U : 0U;
    case DeviceRegister::NIGHT_LIGHT:
      return has_feature(features, device_feature::NIGHT_LIGHT) ? 1U : 0U;
    case DeviceRegister::NIGHT_LIGHT_BRIGHTNESS:
      return has_feature(features, device_feature::NIGHT_LIGHT) ? 2U : 0U;
    default:
      return 0U;
  }
}

/// @brief Return true when @p frame is a 2W CMD_WRITE_PRIVATE (0x20, `0C 61 01 <reg> <val...>`) addressed to @p
/// own_node_id.
[[nodiscard]] inline bool is_heater_push_write_envelope(const IoFrame &frame, const uint8_t own_node_id[NODE_ID_SIZE]) {
  return (frame.ctrl0 & CTRL0_PROTOCOL_1W) == 0 && frame.cmd == CMD_WRITE_PRIVATE &&
         std::memcmp(frame.dst, own_node_id, NODE_ID_SIZE) == 0 &&
         frame.data_len >= PRIVATE_REGISTER_HEADER_SIZE + 1U && frame.data_len <= sizeof(frame.data) &&
         frame.data[0] == PRIVATE_REGISTER_PREFIX && frame.data[1] == PRIVATE_REGISTER_DIRECTION_SET &&
         frame.data[2] == HEATING_REGISTER_HIGH_BYTE;
}

/// @brief Validate an inbound 2W frame as an allowlisted heater push write addressed to @p own_node_id.
/// @param frame Inbound parsed frame.
/// @param own_node_id This hub's 3-byte node ID.
/// @param heater_features Resolved capabilities of the target heater bound to `frame.src`.
/// @return Validated register + value slice, or nullopt if any envelope, allowlist, capability, length or codec check
///         fails.
[[nodiscard]] inline std::optional<HeaterPushWrite> classify_heater_push_write(const IoFrame &frame,
                                                                               const uint8_t own_node_id[NODE_ID_SIZE],
                                                                               DeviceFeatures heater_features) {
  if (!is_heater_push_write_envelope(frame, own_node_id)) {
    return std::nullopt;
  }

  const uint8_t reg_lo = frame.data[3];
  std::optional<DeviceRegister> matched_fn;
  for (uint8_t i = 0; i < static_cast<uint8_t>(DeviceRegister::COUNT); i++) {
    const auto candidate = static_cast<DeviceRegister>(i);
    uint8_t row_hi = 0;
    uint8_t row_lo = 0;
    if (device_register_bytes(candidate, row_hi, row_lo) && row_hi == HEATING_REGISTER_HIGH_BYTE && row_lo == reg_lo) {
      matched_fn = candidate;
      break;
    }
  }
  if (!matched_fn.has_value()) {
    return std::nullopt;
  }

  const size_t expected_len = allowed_heater_push_value_size(*matched_fn, heater_features);
  const size_t actual_len = frame.data_len - PRIVATE_REGISTER_VALUE_OFFSET;
  if (expected_len == 0U || actual_len != expected_len) {
    return std::nullopt;
  }

  const std::span<const uint8_t> value_bytes(frame.data + PRIVATE_REGISTER_VALUE_OFFSET, actual_len);
  if (!decode_register_value(*matched_fn, value_bytes).has_value()) {
    return std::nullopt;
  }
  return HeaterPushWrite{.fn = *matched_fn, .value_bytes = value_bytes};
}

/// @brief Build the Cozytouch-compatible in-session CMD_WRITE_PRIVATE_ACK (0x21 : 0C 61) reply frame.
[[nodiscard]] inline bool build_heater_push_ack(IoFrame &ack, const uint8_t own_node_id[NODE_ID_SIZE],
                                                const uint8_t peer_node_id[NODE_ID_SIZE]) {
  init_frame(ack, /*is_2w=*/true, /*start=*/false, /*end=*/true, /*low_power=*/false);
  set_dst(ack, peer_node_id);
  set_src(ack, own_node_id);
  static constexpr uint8_t ACK_PAYLOAD[] = {
      PRIVATE_REGISTER_PREFIX,
      PRIVATE_REGISTER_DIRECTION_SET,
  };
  return set_cmd(ack, CMD_WRITE_PRIVATE_ACK, ACK_PAYLOAD, sizeof(ACK_PAYLOAD));
}

/// @brief Bounded, fixed-memory TX rate limiter for the 0x21 ACKs answering spoofable 0x20 pushes.
/// @details Two budgets must both allow an ACK: a short per-source window (a sub-node's own burst) and a long window
///          shared by every source (the total transmit time a flood can claim, whatever the number of declared
///          sub-nodes). A refused ACK costs nothing: the pushed value is still stored and verified, and the radiator
///          simply repeats its push.
class PushAckRateLimiter {
 public:
  static constexpr uint32_t WINDOW_MS = 2000;
  static constexpr uint8_t MAX_ACKS_PER_WINDOW = 4;
  static constexpr uint32_t GLOBAL_WINDOW_MS = 60000;
  static constexpr uint8_t MAX_GLOBAL_ACKS_PER_WINDOW = 12;
  static constexpr size_t MAX_TRACKED_SOURCES = 16;

  /// @return true when an ACK may be transmitted for @p src_node_id at @p now_ms; only an allowed ACK is counted.
  [[nodiscard]] bool allow_ack(const uint8_t src_node_id[NODE_ID_SIZE], uint32_t now_ms) {
    if (!this->global_started_ || (now_ms - this->global_window_start_ms_) >= GLOBAL_WINDOW_MS) {
      this->global_window_start_ms_ = now_ms;
      this->global_count_ = 0;
      this->global_started_ = true;
    }
    if (this->global_count_ >= MAX_GLOBAL_ACKS_PER_WINDOW || !this->allow_for_source_(src_node_id, now_ms)) {
      return false;
    }
    ++this->global_count_;
    return true;
  }

 private:
  /// @return true, and counts the ACK, when @p src_node_id still has room in its own short window.
  [[nodiscard]] bool allow_for_source_(const uint8_t src_node_id[NODE_ID_SIZE], uint32_t now_ms) {
    Slot *target = nullptr;
    Slot *oldest = &slots_[0];
    for (Slot &slot : slots_) {
      if (slot.used && std::memcmp(slot.node_id, src_node_id, NODE_ID_SIZE) == 0) {
        target = &slot;
        break;
      }
      if (!slot.used) {
        if (target == nullptr) {
          target = &slot;
        }
      } else if (oldest->used && (now_ms - slot.window_start_ms) > (now_ms - oldest->window_start_ms)) {
        oldest = &slot;
      }
    }
    if (target == nullptr) {
      target = oldest;
    }

    if (!target->used || std::memcmp(target->node_id, src_node_id, NODE_ID_SIZE) != 0 ||
        (now_ms - target->window_start_ms) >= WINDOW_MS) {
      std::memcpy(target->node_id, src_node_id, NODE_ID_SIZE);
      target->window_start_ms = now_ms;
      target->count = 1;
      target->used = true;
      return true;
    }

    if (target->count >= MAX_ACKS_PER_WINDOW) {
      return false;
    }
    ++target->count;
    return true;
  }

  struct Slot {
    uint8_t node_id[NODE_ID_SIZE]{};
    uint32_t window_start_ms{0};
    uint8_t count{0};
    bool used{false};
  };
  std::array<Slot, MAX_TRACKED_SOURCES> slots_{};
  uint32_t global_window_start_ms_{0};
  uint8_t global_count_{0};
  bool global_started_{false};
};

/// @brief Arms at most one authenticated verify poll per heater for a burst of unauthenticated 0x20 pushes, and at most
///        MAX_ARMS_PER_WINDOW polls over GLOBAL_WINDOW_MS across every heater.
/// @details The hub's per-device poll timer is re-armed by every schedule call, so a push repeated every few seconds (a
///          spoofed RF stream) would otherwise move the verification back forever and keep the spoofed value alive.
///          The first push arms the poll; pushes that arrive before it is due leave it where it is. Each armed poll is
///          an authenticated exchange on the air, hence the shared budget; a push it refuses keeps its value until the
///          heater's regular poll reads it again.
///          Times are compared as unsigned elapsed millis() since the arming, exact for any gap below 49.7 days. A
///          signed comparison with a stored due time would read a poll armed more than 24.8 days ago as still pending,
///          and refuse every push of that heater for the next 24.8 days.
class PushVerifyPollGate {
 public:
  static constexpr uint32_t GLOBAL_WINDOW_MS = 60000;
  static constexpr uint8_t MAX_ARMS_PER_WINDOW = 6;

  /// @return true when the caller must arm the verify poll for @p heater_id now: none armed less than @p delay_ms
  ///         before @p now_ms is pending, and the shared budget has room. Only an allowed poll is counted.
  [[nodiscard]] bool should_arm(const std::string &heater_id, uint32_t now_ms, uint32_t delay_ms) {
    const auto it = this->armed_at_ms_.find(heater_id);
    if (it != this->armed_at_ms_.end() && (now_ms - it->second) < delay_ms) {
      return false;
    }
    if (!this->window_started_ || (now_ms - this->window_start_ms_) >= GLOBAL_WINDOW_MS) {
      this->window_start_ms_ = now_ms;
      this->window_count_ = 0;
      this->window_started_ = true;
    }
    if (this->window_count_ >= MAX_ARMS_PER_WINDOW) {
      return false;
    }
    ++this->window_count_;
    this->armed_at_ms_[heater_id] = now_ms;
    return true;
  }

 private:
  /// Heater device_id -> millis() at which its last verify poll was armed. Holds only heaters with `sub_node_id:`.
  std::map<std::string, uint32_t> armed_at_ms_;
  uint32_t window_start_ms_{0};
  uint8_t window_count_{0};
  bool window_started_{false};
};

}  // namespace home_io_control
}  // namespace esphome
