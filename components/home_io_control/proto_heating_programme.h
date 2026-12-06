#pragma once

/// @file proto_heating_programme.h
/// @brief The weekly programme of an Atlantic Divali radiator: where each day lives in registers 0x0131-0x0134, the
/// text the `heating_control` function `set_programme_day` takes, and the bytes a write of one day sends (ADR 0153).
/// @ingroup hioc_protocol
///
/// A day holds up to three comfort periods. Each is a start and an end, counted in half hours from midnight; outside
/// them the radiator heats at its eco temperature, the comfort setpoint minus the eco setback (register 0x0104). A
/// day's record is seven bytes, `<day> <start1> <end1> <start2> <end2> <start3> <end3>`, Monday being day 0 and an
/// unused period `00 00`. Two days share a register, except Monday, whose record follows six bytes of unknown meaning
/// in 0x0131. Read on a Divali H and a Divali V against their displays; an Atlantic Adelis towel dryer keeps the same
/// records in quarter hours (corpus `atlantic_adelis_probe_register_01_sweep`), so the layout is the Divali's only.
///
/// Pure: no radio and no device record.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief The `heating_control` function that writes one day of the programme. It is named after the programme,
/// not after one register: a day lives in one of four registers.
constexpr const char *PROGRAMME_DAY_FUNCTION = "set_programme_day";

/// @brief The diagnostic `heating_control` function that writes one day's record alone, to find a write the Divali
/// takes: it refuses a write of a whole programme register (CMD_ERROR_RESP 0x80, COMMAND_REJECTED). It runs only with
/// `diagnostic_probes: true`, and goes once the trials are over.
constexpr const char *PROGRAMME_RECORD_PROBE_FUNCTION = "probe_programme_record";

/// @brief A register of the heater family that holds one day's record by itself: a Divali H showed Monday's in it while
/// its clock read Sunday. What the radiator keeps it for is not known.
constexpr uint8_t PROGRAMME_RECORD_REGISTER = 0x1E;

constexpr uint8_t PROGRAMME_DAY_COUNT = 7;        ///< Monday (0) to Sunday (6).
constexpr uint8_t PROGRAMME_PERIODS_PER_DAY = 3;  ///< Comfort periods a day holds at most.
/// @brief Bytes of one day's record: the day, then a start and an end per period.
constexpr uint8_t PROGRAMME_RECORD_SIZE = 1 + (2 * PROGRAMME_PERIODS_PER_DAY);
constexpr uint8_t PROGRAMME_SLOTS_PER_HOUR = 2;  ///< The programme counts half hours.
/// @brief The last time a period may end: 24:00. The radiator's own editor offers it.
constexpr uint8_t PROGRAMME_END_OF_DAY = 24 * PROGRAMME_SLOTS_PER_HOUR;

/// @brief One comfort period, in half hours from midnight. {0, 0} is an unused period.
struct ProgrammePeriod {
  uint8_t start{0};  ///< 0 (00:00) to 47 (23:30).
  uint8_t end{0};    ///< 1 (00:30) to 48 (24:00), after start.

  bool operator==(const ProgrammePeriod &) const = default;
};

/// @brief One day of the programme, as a write sends it.
struct ProgrammeDay {
  uint8_t day{0};  ///< 0 Monday to 6 Sunday.
  /// The comfort periods in time order, the unused ones last as {0, 0}.
  std::array<ProgrammePeriod, PROGRAMME_PERIODS_PER_DAY> periods{};

  bool operator==(const ProgrammeDay &) const = default;
};

/// @brief Writes a verified write sends at most: the first, and two more after a write that was not acknowledged or
/// whose read-back differs. A write the device refuses is not sent again. The hub's own choice.
constexpr uint8_t VERIFIED_WRITE_ATTEMPTS = 3;

/// @brief How a write that the hub reads back ended (`set_programme_day`, `set_eco_setback`, and the diagnostic
/// `probe_programme_record`).
enum class VerifiedWriteOutcome : uint8_t {
  VERIFIED,          ///< Written, and a read-back of the register shows exactly what was written.
  REFUSED,           ///< Nothing was written: the device, its model or what its register holds does not allow it.
  REJECTED,          ///< The device answered the write with an error reply (CMD_ERROR_RESP): it refused it.
  NOT_ACKNOWLEDGED,  ///< The last write went out and the device did not acknowledge it.
  NOT_READ_BACK,     ///< The last write was acknowledged, but its read-back got no answer or another value.
};

/// @brief What a verified write did, for the action's result.
struct VerifiedWriteResult {
  VerifiedWriteOutcome outcome{VerifiedWriteOutcome::REFUSED};
  uint8_t writes{0};    ///< Writes sent, VERIFIED_WRITE_ATTEMPTS at most.
  std::string message;  ///< Why nothing was written, what the device refused, or what the last read-back showed.
};

/// @brief Where a day's record lives.
struct ProgrammeDayLayout {
  uint8_t register_low;   ///< Low byte of the register, in the heater family 0x01.
  uint8_t value_size;     ///< Bytes the register holds: 13 for 0x0131, 14 for 0x0132-0x0133, 16 for 0x0134.
  uint8_t record_offset;  ///< Where the day's record starts among them.
};

/// @param day 0 Monday to 6 Sunday.
/// @return Where the day lives on a Divali; nullopt for a day above 6.
std::optional<ProgrammeDayLayout> programme_day_layout(uint8_t day);

/// @brief Read the value of `set_programme_day`: a day, then its comfort periods.
/// @details The day is `mon`, `tue`, `wed`, `thu`, `fri`, `sat` or `sun`, in any case. Each period is
///          `HH:MM-HH:MM`, on the hour or the half hour, from 00:00 to 24:00; periods are separated by spaces or
///          commas and may come in any order. A day alone has no comfort period: the radiator stays in eco all day.
///          Refused: an unknown day, more than three periods, a time that is not on the hour or the half hour or not
///          within the day, a period that does not end after it starts, and two periods that overlap or touch (one
///          that ends when the next starts is one period, and is written as one).
/// @param text The value argument, as the action received it.
/// @param[out] error The caller-facing reason, when the text is refused.
/// @return The day with its periods in time order; nullopt when refused.
std::optional<ProgrammeDay> parse_programme_day(std::string_view text, std::string &error);

/// @brief Read the value of the diagnostic `probe_programme_record`: a register, then a day as `set_programme_day`
/// takes it (`0x33 thu 07:00-08:00`).
/// @details The register is `0x`-prefixed hex, its low byte (`0x33`) or the whole register of the heater family
///          (`0x0133`). It must be 0x011E, or the register that holds the day when the day's record opens it: Tuesday
///          (0x0132), Thursday (0x0133) or Saturday (0x0134). There, a radiator that takes a short value as the
///          register's first bytes and one that takes it as the day's record change the same seven bytes, so neither
///          another day's record nor the six bytes that open 0x0131 can be written over.
/// @param text The value argument, as the action received it.
/// @param[out] register_low The register's low byte, when the text is accepted.
/// @param[out] error The caller-facing reason, when the text is refused.
/// @return The day with its periods in time order; nullopt when refused.
std::optional<ProgrammeDay> parse_programme_record_probe(std::string_view text, uint8_t &register_low,
                                                         std::string &error);

/// @return The seven bytes of the day's record.
std::array<uint8_t, PROGRAMME_RECORD_SIZE> encode_programme_day(const ProgrammeDay &day);

/// @brief The register's value with one day's record replaced and every other byte kept as read.
/// @details Refuses a value that does not have the Divali's layout: another size, or a record of the register that
///          does not start with its own day. A radiator that keeps its programme elsewhere is then never written.
/// @param current The register's value bytes, as the radiator answered a read of it.
/// @param day The day to write.
/// @param[out] error The caller-facing reason, when the value is refused.
/// @return The value to write; nullopt when refused.
std::optional<std::vector<uint8_t>> splice_programme_day(std::span<const uint8_t> current, const ProgrammeDay &day,
                                                         std::string &error);

/// @brief Build the CMD_WRITE_PRIVATE (0x20) payload that writes a register of the heater family:
/// `0C 61 01 <register> <value...>`.
/// @param register_low Low byte of the register.
/// @param value The value bytes.
/// @return The payload; empty when it would not fit in one frame.
std::vector<uint8_t> encode_programme_register_write(uint8_t register_low, std::span<const uint8_t> value);

/// @return The day as the action's messages show it: `thu 07:00-08:00 12:00-13:30`, or `thu` with no comfort period.
std::string format_programme_day(const ProgrammeDay &day);

/// @param model_name The heater's model name (register 0x0119), as format_heater_model_name() renders it.
/// @return true for an Atlantic Divali ("Divali H", "Divali V"), whose programme layout this file describes.
bool is_divali_model_name(std::string_view model_name);

}  // namespace home_io_control
}  // namespace esphome
