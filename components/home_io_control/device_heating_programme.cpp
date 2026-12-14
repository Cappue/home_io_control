/// @file device_heating_programme.cpp
/// @brief The weekly programme of an Atlantic Divali radiator: the action's text, a day's record and its write.
/// @ingroup hioc_devices

#include "device_heating_programme.h"

#include "device_heating.h"
#include "proto_private_registers.h"
#include "proto_sizes.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace esphome {
namespace home_io_control {

namespace {

constexpr uint8_t MINUTES_PER_HOUR = 60;
constexpr uint8_t MINUTES_PER_SLOT = MINUTES_PER_HOUR / PROGRAMME_SLOTS_PER_HOUR;
constexpr uint8_t HOURS_PER_DAY = 24;
constexpr uint8_t DECIMAL_BASE = 10;
constexpr size_t TIME_DIGITS_MAX = 2;

/// The day names the action takes, in day order (Monday = 0).
constexpr std::array<const char *, PROGRAMME_DAY_COUNT> DAY_NAMES = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};

constexpr const char *DAY_ERROR = "the value must start with a day: mon, tue, wed, thu, fri, sat or sun";
constexpr const char *PERIOD_FORMAT_ERROR = "a comfort period must read HH:MM-HH:MM";
constexpr const char *HALF_HOUR_ERROR = "a time must be on the hour or the half hour, from 00:00 to 24:00";
constexpr const char *ORDER_ERROR = "a comfort period must end after it starts";
constexpr const char *COUNT_ERROR = "a day holds at most 3 comfort periods";
constexpr const char *OVERLAP_ERROR = "comfort periods must not overlap or touch; write touching periods as one";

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

/// Room for a value with one decimal: a register of tenths holds at most 6553.5, and the buffer leaves room beyond.
constexpr size_t TENTHS_TEXT_SIZE = 16;

/// One decimal, as the registers hold tenths: `3.5`, `19.0`. A JSON number as well.
std::string format_tenths(float value) {
  char text[TENTHS_TEXT_SIZE];
  snprintf(text, sizeof(text), "%.1f", static_cast<double>(value));
  return text;
}

}  // namespace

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

std::array<uint8_t, PROGRAMME_RECORD_SIZE> encode_programme_day(const ProgrammeDay &day) {
  std::array<uint8_t, PROGRAMME_RECORD_SIZE> record{};
  record[0] = day.day;
  for (size_t i = 0; i < day.periods.size(); i++) {
    record[1 + (2 * i)] = day.periods[i].start;
    record[2 + (2 * i)] = day.periods[i].end;
  }
  return record;
}

std::optional<std::array<uint8_t, PROGRAMME_RECORD_SIZE>> programme_day_record(std::span<const uint8_t> value,
                                                                               uint8_t day, std::string &error) {
  if (day >= PROGRAMME_DAY_COUNT) {
    error = DAY_ERROR;
    return std::nullopt;
  }
  const std::string day_name = DAY_NAMES[day];
  if (value.size() != PROGRAMME_RECORD_SIZE) {
    error = "the programme read for " + day_name + " holds " + std::to_string(value.size()) + " bytes instead of " +
            std::to_string(PROGRAMME_RECORD_SIZE) + ": not the Divali layout";
    return std::nullopt;
  }
  // A record that names another day is never taken for this one.
  if (value[0] != day) {
    error = "the programme read for " + day_name + " answers another day's record: not the Divali layout";
    return std::nullopt;
  }
  std::array<uint8_t, PROGRAMME_RECORD_SIZE> record{};
  std::copy_n(value.begin(), PROGRAMME_RECORD_SIZE, record.begin());
  return record;
}

std::vector<uint8_t> encode_programme_day_write(const ProgrammeDay &day) {
  static_assert(PRIVATE_REGISTER_HEADER_SIZE + PROGRAMME_RECORD_SIZE <= FRAME_MAX_DATA_SIZE,
                "a day's record fits in one frame");
  const std::array<uint8_t, PROGRAMME_RECORD_SIZE> record = encode_programme_day(day);
  std::vector<uint8_t> payload(PRIVATE_REGISTER_HEADER_SIZE + PROGRAMME_RECORD_SIZE);
  write_private_register_header(PRIVATE_REGISTER_DIRECTION_SET, HEATING_REGISTER_HIGH_BYTE, PROGRAMME_RECORD_REGISTER,
                                payload.data());
  std::copy(record.begin(), record.end(), payload.begin() + PRIVATE_REGISTER_HEADER_SIZE);
  return payload;
}

ProgrammeDay decode_programme_day(const std::array<uint8_t, PROGRAMME_RECORD_SIZE> &record) {
  ProgrammeDay day;
  day.day = record[0];
  for (size_t i = 0; i < day.periods.size(); i++) {
    day.periods[i].start = record[1 + (2 * i)];
    day.periods[i].end = record[2 + (2 * i)];
  }
  return day;
}

const char *programme_day_name(uint8_t day) { return day < PROGRAMME_DAY_COUNT ? DAY_NAMES[day] : "?"; }

std::string format_programme_day(const ProgrammeDay &day) {
  std::string text = programme_day_name(day.day);
  for (const ProgrammePeriod &period : day.periods) {
    if (is_used(period))
      text += " " + format_slot(period.start) + "-" + format_slot(period.end);
  }
  return text;
}

std::string format_programme_reading(const ProgrammeReading &reading) {
  std::string text;
  for (const ProgrammeDay &day : reading.days)
    text += format_programme_day(day) + "; ";
  return text + "eco_setback " + format_tenths(reading.eco_setback_k) + "; comfort_setpoint " +
         format_tenths(reading.comfort_setpoint_c);
}

std::string programme_reading_json(const ProgrammeReading &reading) {
  std::string json = "{";
  for (uint8_t day = 0; day < PROGRAMME_DAY_COUNT; day++) {
    json += std::string("\"") + DAY_NAMES[day] + "\":[";
    bool first = true;
    for (const ProgrammePeriod &period : reading.days[day].periods) {
      if (!is_used(period))
        continue;
      json += std::string(first ? "" : ",") + "\"" + format_slot(period.start) + "-" + format_slot(period.end) + "\"";
      first = false;
    }
    json += "],";
  }
  return json + "\"eco_setback\":" + format_tenths(reading.eco_setback_k) +
         ",\"comfort_setpoint\":" + format_tenths(reading.comfort_setpoint_c) + "}";
}

bool is_divali_model_name(std::string_view model_name) {
  constexpr std::string_view divali = "divali";
  return model_name.size() >= divali.size() && lower_case(model_name.substr(0, divali.size())) == divali;
}

}  // namespace home_io_control
}  // namespace esphome
