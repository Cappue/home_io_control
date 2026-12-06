/// @file proto_heating_programme.cpp
/// @brief The weekly programme of an Atlantic Divali radiator: layout, the action's text, and the write of one day.
/// @ingroup hioc_protocol

#include "proto_heating_programme.h"

#include "proto_heating.h"
#include "proto_private_registers.h"
#include "proto_sizes.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <system_error>

namespace esphome {
namespace home_io_control {

namespace {

constexpr uint8_t MINUTES_PER_HOUR = 60;
constexpr uint8_t MINUTES_PER_SLOT = MINUTES_PER_HOUR / PROGRAMME_SLOTS_PER_HOUR;
constexpr uint8_t HOURS_PER_DAY = 24;
constexpr uint8_t DECIMAL_BASE = 10;
constexpr int HEX_BASE = 16;
constexpr size_t TIME_DIGITS_MAX = 2;
constexpr size_t LOW_BYTE_DIGITS = 2;      ///< `0x33`: the register's own byte.
constexpr size_t REGISTER_DIGITS_MAX = 4;  ///< `0x0133`: the family byte and the register's own.
constexpr unsigned BITS_PER_BYTE = 8;
constexpr unsigned BYTE_MAX = 0xFF;

/// The day names the action takes, in day order (Monday = 0).
constexpr std::array<const char *, PROGRAMME_DAY_COUNT> DAY_NAMES = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};

/// Where each day lives, in day order. Monday follows the six bytes that open 0x0131; 0x0134 ends with two bytes
/// that follow the programme source (00 00 for the internal programme, 00 01 for an external pilot).
constexpr std::array<ProgrammeDayLayout, PROGRAMME_DAY_COUNT> DIVALI_LAYOUT = {{
    {0x31, 13, 6},  // Monday
    {0x32, 14, 0},  // Tuesday
    {0x32, 14, 7},  // Wednesday
    {0x33, 14, 0},  // Thursday
    {0x33, 14, 7},  // Friday
    {0x34, 16, 0},  // Saturday
    {0x34, 16, 7},  // Sunday
}};

constexpr const char *DAY_ERROR = "the value must start with a day: mon, tue, wed, thu, fri, sat or sun";
constexpr const char *PERIOD_FORMAT_ERROR = "a comfort period must read HH:MM-HH:MM";
constexpr const char *HALF_HOUR_ERROR = "a time must be on the hour or the half hour, from 00:00 to 24:00";
constexpr const char *ORDER_ERROR = "a comfort period must end after it starts";
constexpr const char *COUNT_ERROR = "a day holds at most 3 comfort periods";
constexpr const char *OVERLAP_ERROR = "comfort periods must not overlap or touch; write touching periods as one";
constexpr const char *RECORD_REGISTER_ERROR =
    "the value must start with the register to write: 0x1E, or the day's own register for tue (0x32), thu (0x33) or "
    "sat (0x34)";

std::string lower_case(std::string_view text) {
  std::string lowered(text);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lowered;
}

/// Split on spaces, tabs and commas; empty pieces are dropped.
std::vector<std::string_view> split_tokens(std::string_view text) {
  std::vector<std::string_view> tokens;
  size_t start = 0;
  while (start < text.size()) {
    while (start < text.size() && (std::isspace(static_cast<unsigned char>(text[start])) != 0 || text[start] == ','))
      start++;
    size_t end = start;
    while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end])) == 0 && text[end] != ',')
      end++;
    if (end > start)
      tokens.push_back(text.substr(start, end - start));
    start = end;
  }
  return tokens;
}

/// A number of one or two digits, nothing else.
std::optional<uint8_t> parse_small_number(std::string_view digits) {
  if (digits.empty() || digits.size() > TIME_DIGITS_MAX)
    return std::nullopt;
  uint8_t value = 0;
  for (const char c : digits) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0)
      return std::nullopt;
    value = static_cast<uint8_t>((value * DECIMAL_BASE) + (c - '0'));
  }
  return value;
}

enum class TimeParse : uint8_t { OK, MALFORMED, NOT_A_SLOT };

/// `H:MM` or `HH:MM` on the hour or the half hour, 00:00 to 24:00, as a half-hour slot.
TimeParse parse_slot(std::string_view text, uint8_t &slot) {
  const size_t colon = text.find(':');
  if (colon == std::string_view::npos || text.size() - colon - 1 != TIME_DIGITS_MAX)
    return TimeParse::MALFORMED;
  const std::optional<uint8_t> hours = parse_small_number(text.substr(0, colon));
  const std::optional<uint8_t> minutes = parse_small_number(text.substr(colon + 1));
  if (!hours || !minutes)
    return TimeParse::MALFORMED;
  if (*minutes % MINUTES_PER_SLOT != 0 || *minutes >= MINUTES_PER_HOUR || *hours > HOURS_PER_DAY ||
      (*hours == HOURS_PER_DAY && *minutes != 0))
    return TimeParse::NOT_A_SLOT;
  slot = static_cast<uint8_t>((*hours * PROGRAMME_SLOTS_PER_HOUR) + (*minutes / MINUTES_PER_SLOT));
  return TimeParse::OK;
}

std::string format_slot(uint8_t slot) {
  // Sized for any byte, not only the slots a parse gives (up to 24:00): 255 half hours print as 127:30.
  char text[sizeof("127:30")];
  snprintf(text, sizeof(text), "%02u:%02u", static_cast<unsigned>(slot / PROGRAMME_SLOTS_PER_HOUR),
           static_cast<unsigned>((slot % PROGRAMME_SLOTS_PER_HOUR) * MINUTES_PER_SLOT));
  return text;
}

bool is_used(const ProgrammePeriod &period) { return period.end != 0; }

/// `0x33` or `0x0133`: the low byte of a register of the heater family. Nothing else.
std::optional<uint8_t> parse_heater_register(std::string_view text) {
  constexpr std::string_view prefix = "0x";
  if (text.size() <= prefix.size() || text.size() > prefix.size() + REGISTER_DIGITS_MAX ||
      lower_case(text.substr(0, prefix.size())) != prefix)
    return std::nullopt;
  const std::string_view digits = text.substr(prefix.size());
  unsigned value = 0;
  const auto [end, status] = std::from_chars(digits.data(), digits.data() + digits.size(), value, HEX_BASE);
  if (status != std::errc() || end != digits.data() + digits.size())
    return std::nullopt;
  // Written in full, the register must be of the heater family: `0x0033` is not `0x33`.
  if (digits.size() > LOW_BYTE_DIGITS && (value >> BITS_PER_BYTE) != static_cast<unsigned>(HEATING_REGISTER_HIGH_BYTE))
    return std::nullopt;
  return static_cast<uint8_t>(value & BYTE_MAX);
}

/// Where a day's record may go alone: 0x011E, or the day's own register when the record opens it.
bool record_may_go_alone(uint8_t register_low, uint8_t day) {
  if (register_low == PROGRAMME_RECORD_REGISTER)
    return true;
  const std::optional<ProgrammeDayLayout> layout = programme_day_layout(day);
  return layout && layout->register_low == register_low && layout->record_offset == 0;
}

}  // namespace

std::optional<ProgrammeDayLayout> programme_day_layout(uint8_t day) {
  if (day >= PROGRAMME_DAY_COUNT)
    return std::nullopt;
  return DIVALI_LAYOUT[day];
}

std::optional<ProgrammeDay> parse_programme_day(std::string_view text, std::string &error) {
  const std::vector<std::string_view> tokens = split_tokens(text);
  if (tokens.empty()) {
    error = DAY_ERROR;
    return std::nullopt;
  }
  const std::string day_name = lower_case(tokens.front());
  const auto *found =
      std::find_if(DAY_NAMES.begin(), DAY_NAMES.end(), [&](const char *name) { return day_name == name; });
  if (found == DAY_NAMES.end()) {
    error = DAY_ERROR;
    return std::nullopt;
  }
  if (tokens.size() - 1 > PROGRAMME_PERIODS_PER_DAY) {
    error = COUNT_ERROR;
    return std::nullopt;
  }

  ProgrammeDay day;
  day.day = static_cast<uint8_t>(found - DAY_NAMES.begin());
  std::vector<ProgrammePeriod> periods;
  for (size_t i = 1; i < tokens.size(); i++) {
    const std::string_view token = tokens[i];
    const size_t dash = token.find('-');
    if (dash == std::string_view::npos) {
      error = PERIOD_FORMAT_ERROR;
      return std::nullopt;
    }
    ProgrammePeriod period;
    const TimeParse start = parse_slot(token.substr(0, dash), period.start);
    const TimeParse end = parse_slot(token.substr(dash + 1), period.end);
    if (start == TimeParse::MALFORMED || end == TimeParse::MALFORMED) {
      error = PERIOD_FORMAT_ERROR;
      return std::nullopt;
    }
    // 24:00 ends the day: it is an end, never a start.
    if (start == TimeParse::NOT_A_SLOT || end == TimeParse::NOT_A_SLOT || period.start >= PROGRAMME_END_OF_DAY) {
      error = HALF_HOUR_ERROR;
      return std::nullopt;
    }
    if (period.end <= period.start) {
      error = ORDER_ERROR;
      return std::nullopt;
    }
    periods.push_back(period);
  }

  std::sort(periods.begin(), periods.end(),
            [](const ProgrammePeriod &a, const ProgrammePeriod &b) { return a.start < b.start; });
  for (size_t i = 1; i < periods.size(); i++) {
    if (periods[i].start <= periods[i - 1].end) {
      error = OVERLAP_ERROR;
      return std::nullopt;
    }
  }
  std::copy(periods.begin(), periods.end(), day.periods.begin());
  return day;
}

std::optional<ProgrammeDay> parse_programme_record_probe(std::string_view text, uint8_t &register_low,
                                                         std::string &error) {
  const std::vector<std::string_view> tokens = split_tokens(text);
  const std::optional<uint8_t> target = tokens.empty() ? std::nullopt : parse_heater_register(tokens.front());
  if (!target) {
    error = RECORD_REGISTER_ERROR;
    return std::nullopt;
  }
  // The day and its periods follow the register, as set_programme_day takes them.
  std::string day_text;
  for (size_t i = 1; i < tokens.size(); i++) {
    day_text += tokens[i];
    day_text += ' ';
  }
  const std::optional<ProgrammeDay> day = parse_programme_day(day_text, error);
  if (!day)
    return std::nullopt;
  if (!record_may_go_alone(*target, day->day)) {
    error = RECORD_REGISTER_ERROR;
    return std::nullopt;
  }
  register_low = *target;
  return day;
}

std::array<uint8_t, PROGRAMME_RECORD_SIZE> encode_programme_day(const ProgrammeDay &day) {
  std::array<uint8_t, PROGRAMME_RECORD_SIZE> record{};
  record[0] = day.day;
  for (size_t i = 0; i < day.periods.size(); i++) {
    record[1 + (2 * i)] = day.periods[i].start;
    record[2 + (2 * i)] = day.periods[i].end;
  }
  return record;
}

std::optional<std::vector<uint8_t>> splice_programme_day(std::span<const uint8_t> current, const ProgrammeDay &day,
                                                         std::string &error) {
  const std::optional<ProgrammeDayLayout> layout = programme_day_layout(day.day);
  if (!layout) {
    error = DAY_ERROR;
    return std::nullopt;
  }
  if (current.size() != layout->value_size) {
    error = "the programme register holds " + std::to_string(current.size()) + " bytes instead of " +
            std::to_string(layout->value_size) + ": not the Divali layout";
    return std::nullopt;
  }
  // Every record of the register must start with its own day, so a register that holds something else is never
  // written over.
  for (uint8_t other = 0; other < PROGRAMME_DAY_COUNT; other++) {
    const ProgrammeDayLayout &other_layout = DIVALI_LAYOUT[other];
    if (other_layout.register_low == layout->register_low && current[other_layout.record_offset] != other) {
      error =
          "the programme register does not hold " + std::string(DAY_NAMES[other]) + " where the Divali layout has it";
      return std::nullopt;
    }
  }
  std::vector<uint8_t> spliced(current.begin(), current.end());
  const std::array<uint8_t, PROGRAMME_RECORD_SIZE> record = encode_programme_day(day);
  std::copy(record.begin(), record.end(), spliced.begin() + layout->record_offset);
  return spliced;
}

std::vector<uint8_t> encode_programme_register_write(uint8_t register_low, std::span<const uint8_t> value) {
  if (value.empty() || PRIVATE_REGISTER_HEADER_SIZE + value.size() > FRAME_MAX_DATA_SIZE)
    return {};
  std::vector<uint8_t> payload(PRIVATE_REGISTER_HEADER_SIZE + value.size());
  write_private_register_header(PRIVATE_REGISTER_DIRECTION_SET, HEATING_REGISTER_HIGH_BYTE, register_low,
                                payload.data());
  std::copy(value.begin(), value.end(), payload.begin() + PRIVATE_REGISTER_HEADER_SIZE);
  return payload;
}

std::string format_programme_day(const ProgrammeDay &day) {
  std::string text = day.day < PROGRAMME_DAY_COUNT ? DAY_NAMES[day.day] : "?";
  for (const ProgrammePeriod &period : day.periods) {
    if (is_used(period))
      text += " " + format_slot(period.start) + "-" + format_slot(period.end);
  }
  return text;
}

bool is_divali_model_name(std::string_view model_name) {
  constexpr std::string_view divali = "divali";
  return model_name.size() >= divali.size() && lower_case(model_name.substr(0, divali.size())) == divali;
}

}  // namespace home_io_control
}  // namespace esphome
