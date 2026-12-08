/// @file heating_programme_test.cpp
/// @brief The weekly programme of an Atlantic Divali (proto_heating_programme.h): where each day lives, the text of
/// `set_programme_day` and its refusals, a day's record, the record read out of a register read on a Divali, and the
/// write payload.

#include "proto_heating_programme.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

using Bytes = std::vector<uint8_t>;

/// Registers 0x0131-0x0134 of a Divali H in its internal programme: Monday 05:30-06:00, Sunday 09:00-10:00, every
/// other day empty, as its display showed them.
const Bytes DIVALI_H_0131 = {0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x0C, 0x00, 0x00, 0x00, 0x00};
const Bytes DIVALI_H_0133 = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const Bytes DIVALI_H_0134 = {0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06,
                             0x12, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

ProgrammeDay parsed(const std::string &text) {
  std::string error;
  const std::optional<ProgrammeDay> day = parse_programme_day(text, error);
  EXPECT_TRUE(day.has_value()) << text << ": " << error;
  return day.value_or(ProgrammeDay{});
}

std::string refusal(const std::string &text) {
  std::string error;
  EXPECT_FALSE(parse_programme_day(text, error).has_value()) << text;
  return error;
}

using Record = std::array<uint8_t, PROGRAMME_RECORD_SIZE>;

Record record_of(const Bytes &value, uint8_t day) {
  std::string error;
  const std::optional<Record> record = programme_day_record(value, day, error);
  EXPECT_TRUE(record.has_value()) << static_cast<int>(day) << ": " << error;
  return record.value_or(Record{});
}

}  // namespace

// === Layout ===

TEST(HeatingProgrammeLayout, EachDayHasItsRegisterItsSizeAndItsOffset) {
  const std::vector<std::array<uint8_t, 3>> expected = {
      {0x31, 13, 6}, {0x32, 14, 0}, {0x32, 14, 7}, {0x33, 14, 0}, {0x33, 14, 7}, {0x34, 16, 0}, {0x34, 16, 7},
  };
  for (uint8_t day = 0; day < PROGRAMME_DAY_COUNT; day++) {
    const auto layout = programme_day_layout(day);
    ASSERT_TRUE(layout.has_value()) << static_cast<int>(day);
    EXPECT_EQ(layout->register_low, expected[day][0]) << static_cast<int>(day);
    EXPECT_EQ(layout->value_size, expected[day][1]) << static_cast<int>(day);
    EXPECT_EQ(layout->record_offset, expected[day][2]) << static_cast<int>(day);
  }
  EXPECT_FALSE(programme_day_layout(PROGRAMME_DAY_COUNT).has_value());
}

// === The action's text ===

TEST(HeatingProgrammeParse, ADayAndItsPeriodsBecomeHalfHourSlotsInTimeOrder) {
  const ProgrammeDay day = parsed("thu 12:00-13:30 07:00-08:00");
  EXPECT_EQ(day.day, 3);
  EXPECT_EQ(day.periods[0], (ProgrammePeriod{14, 16}));
  EXPECT_EQ(day.periods[1], (ProgrammePeriod{24, 27}));
  EXPECT_EQ(day.periods[2], (ProgrammePeriod{0, 0})) << "an unused period is 00 00";
}

TEST(HeatingProgrammeParse, ADayAloneHasNoComfortPeriod) {
  const ProgrammeDay day = parsed("  Sun ");
  EXPECT_EQ(day.day, 6);
  for (const ProgrammePeriod &period : day.periods)
    EXPECT_EQ(period, (ProgrammePeriod{0, 0}));
}

TEST(HeatingProgrammeParse, CommasCaseAndOneDigitHoursAreAccepted) {
  const ProgrammeDay day = parsed("MON 4:00-6:00, 10:30-11:30,13:00-16:00");
  EXPECT_EQ(day.day, 0);
  EXPECT_EQ(day.periods[0], (ProgrammePeriod{8, 12}));
  EXPECT_EQ(day.periods[1], (ProgrammePeriod{21, 23}));
  EXPECT_EQ(day.periods[2], (ProgrammePeriod{26, 32}));
}

TEST(HeatingProgrammeParse, TheDayRunsFromMidnightTo2400) {
  const ProgrammeDay day = parsed("sat 00:00-06:00 22:00-24:00");
  EXPECT_EQ(day.periods[0], (ProgrammePeriod{0, 12}));
  EXPECT_EQ(day.periods[1], (ProgrammePeriod{44, PROGRAMME_END_OF_DAY}));
}

TEST(HeatingProgrammeParse, EveryRefusalSaysWhy) {
  const std::string day = "the value must start with a day: mon, tue, wed, thu, fri, sat or sun";
  const std::string format = "a comfort period must read HH:MM-HH:MM";
  const std::string slot = "a time must be on the hour or the half hour, from 00:00 to 24:00";
  EXPECT_EQ(refusal(""), day);
  EXPECT_EQ(refusal("thursday 07:00-08:00"), day);
  EXPECT_EQ(refusal("07:00-08:00"), day);
  EXPECT_EQ(refusal("thu 07:00"), format);
  EXPECT_EQ(refusal("thu 07h00-08h00"), format);
  EXPECT_EQ(refusal("thu 7:0-8:00"), format);
  EXPECT_EQ(refusal("thu 07:00-08:00-09:00"), format);
  EXPECT_EQ(refusal("thu 07:15-08:00"), slot);
  EXPECT_EQ(refusal("thu 07:00-08:45"), slot);
  EXPECT_EQ(refusal("thu 23:00-24:30"), slot);
  EXPECT_EQ(refusal("thu 23:00-25:00"), slot);
  EXPECT_EQ(refusal("thu 24:00-24:00"), slot) << "24:00 ends the day, it starts nothing";
  EXPECT_EQ(refusal("thu 08:00-07:00"), "a comfort period must end after it starts");
  EXPECT_EQ(refusal("thu 08:00-08:00"), "a comfort period must end after it starts");
  EXPECT_EQ(refusal("thu 01:00-02:00 03:00-04:00 05:00-06:00 07:00-08:00"), "a day holds at most 3 comfort periods");
  EXPECT_EQ(refusal("thu 07:00-09:00 08:00-10:00"),
            "comfort periods must not overlap or touch; write touching periods as one");
  EXPECT_EQ(refusal("thu 07:00-08:00 08:00-09:00"),
            "comfort periods must not overlap or touch; write touching periods as one");
}

// === A day's record, and the record a register holds ===

TEST(HeatingProgrammeRecord, ARecordIsTheDayThenAStartAndAnEndPerPeriod) {
  EXPECT_EQ(encode_programme_day(parsed("tue 10:30-11:30 13:00-16:00")),
            (Record{0x01, 0x15, 0x17, 0x1A, 0x20, 0x00, 0x00}))
      << "the Tuesday a Divali H showed as 10:30-11:30 and 13:00-16:00";
}

TEST(HeatingProgrammeRecordIn, EachDayIsReadWhereTheLayoutHasIt) {
  EXPECT_EQ(record_of(DIVALI_H_0131, 0), (Record{0x00, 0x0B, 0x0C, 0x00, 0x00, 0x00, 0x00})) << "after six bytes";
  EXPECT_EQ(record_of(DIVALI_H_0133, 3), (Record{0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(record_of(DIVALI_H_0133, 4), (Record{0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(record_of(DIVALI_H_0134, 5), (Record{0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(record_of(DIVALI_H_0134, 6), (Record{0x06, 0x12, 0x14, 0x00, 0x00, 0x00, 0x00}));
}

TEST(HeatingProgrammeRecordIn, TheBytesAroundTheRecordsAreNotLookedAt) {
  // The fourth byte of 0x0131 reads 00 or 01 from one read to the next on the same radiator.
  Bytes header_moved = DIVALI_H_0131;
  header_moved[3] = 0x00;
  EXPECT_EQ(record_of(header_moved, 0), record_of(DIVALI_H_0131, 0));

  // 0x0134 ends with 00 01 while the programme source is the external pilot.
  Bytes external = DIVALI_H_0134;
  external[15] = 0x01;
  EXPECT_EQ(record_of(external, 6), record_of(DIVALI_H_0134, 6));
}

TEST(HeatingProgrammeRecordIn, ARegisterWithoutTheDivaliLayoutIsNeverTakenForTheProgramme) {
  std::string error;
  const Bytes too_short(DIVALI_H_0133.begin(), DIVALI_H_0133.end() - 1);
  EXPECT_FALSE(programme_day_record(too_short, 3, error).has_value());
  EXPECT_EQ(error, "the programme register holds 13 bytes instead of 14: not the Divali layout");

  Bytes other_day = DIVALI_H_0133;
  other_day[7] = 0x05;
  EXPECT_FALSE(programme_day_record(other_day, 3, error).has_value()) << "the partner record is checked";
  EXPECT_EQ(error, "the programme register does not hold fri where the Divali layout has it");

  EXPECT_FALSE(programme_day_record(Bytes{}, 3, error).has_value()) << "an empty answer";
  EXPECT_FALSE(programme_day_record(DIVALI_H_0133, PROGRAMME_DAY_COUNT, error).has_value()) << "no eighth day";
}

// === The write payload ===

TEST(HeatingProgrammeWrite, ADayIsWrittenAsItsRecordTo011E) {
  // The write that put the Bureau's Monday back on 2026-12-07, acknowledged and read back in 0x0131.
  EXPECT_EQ(encode_programme_day_write(parsed("mon 04:00-06:00")),
            (Bytes{0x0C, 0x61, 0x01, 0x1E, 0x00, 0x08, 0x0C, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(encode_programme_day_write(parsed("fri")),
            (Bytes{0x0C, 0x61, 0x01, 0x1E, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}))
      << "a day with no comfort period";
}

// === Messages and the model ===

TEST(HeatingProgrammeFormat, ADayReadsAsTheActionTakesIt) {
  EXPECT_EQ(format_programme_day(parsed("thu 12:00-13:30 07:00-08:00")), "thu 07:00-08:00 12:00-13:30");
  EXPECT_EQ(format_programme_day(parsed("sun 22:00-24:00")), "sun 22:00-24:00");
  EXPECT_EQ(format_programme_day(parsed("wed")), "wed");
}

TEST(HeatingProgrammeModel, OnlyADivaliHasThisLayout) {
  EXPECT_TRUE(is_divali_model_name("Divali H"));
  EXPECT_TRUE(is_divali_model_name("Divali V"));
  EXPECT_TRUE(is_divali_model_name("DIVALI"));
  EXPECT_FALSE(is_divali_model_name("ADELIS 2 DIGIT"));
  EXPECT_FALSE(is_divali_model_name("Divo"));
  EXPECT_FALSE(is_divali_model_name(""));
}
