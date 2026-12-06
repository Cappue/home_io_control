/// @file heating_programme_test.cpp
/// @brief The weekly programme of an Atlantic Divali (proto_heating_programme.h): where each day lives, the text of
/// `set_programme_day` and its refusals, a day's record, the splice into a register read on a Divali, and the write
/// payload.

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

Bytes spliced(const Bytes &current, const std::string &text) {
  std::string error;
  const auto value = splice_programme_day(current, parsed(text), error);
  EXPECT_TRUE(value.has_value()) << text << ": " << error;
  return value.value_or(Bytes{});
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

// === A day's record and the splice ===

TEST(HeatingProgrammeRecord, ARecordIsTheDayThenAStartAndAnEndPerPeriod) {
  EXPECT_EQ(encode_programme_day(parsed("tue 10:30-11:30 13:00-16:00")),
            (std::array<uint8_t, PROGRAMME_RECORD_SIZE>{0x01, 0x15, 0x17, 0x1A, 0x20, 0x00, 0x00}))
      << "the Tuesday a Divali H showed as 10:30-11:30 and 13:00-16:00";
}

TEST(HeatingProgrammeSplice, ARewriteOfWhatTheRegisterHoldsGivesTheSameBytes) {
  EXPECT_EQ(spliced(DIVALI_H_0133, "thu"), DIVALI_H_0133);
  EXPECT_EQ(spliced(DIVALI_H_0133, "fri"), DIVALI_H_0133);
}

TEST(HeatingProgrammeSplice, OnlyTheDaysRecordChanges) {
  Bytes expected = DIVALI_H_0133;
  expected[1] = 0x0E;
  expected[2] = 0x10;
  EXPECT_EQ(spliced(DIVALI_H_0133, "thu 07:00-08:00"), expected);
}

TEST(HeatingProgrammeSplice, MondayKeepsTheSixBytesBeforeItAndSundayTheTwoAfterIt) {
  Bytes monday = DIVALI_H_0131;
  monday[7] = 0x08;
  EXPECT_EQ(spliced(DIVALI_H_0131, "mon 04:00-06:00"), monday);

  Bytes external = DIVALI_H_0134;
  external[15] = 0x01;  // what the register ends with while the programme source is the external pilot
  Bytes sunday = external;
  sunday[8] = 0x00;
  sunday[9] = 0x00;
  EXPECT_EQ(spliced(external, "sun"), sunday);
}

TEST(HeatingProgrammeSplice, ARegisterWithoutTheDivaliLayoutIsNeverWrittenOver) {
  std::string error;
  const Bytes too_short(DIVALI_H_0133.begin(), DIVALI_H_0133.end() - 1);
  EXPECT_FALSE(splice_programme_day(too_short, parsed("thu"), error).has_value());
  EXPECT_EQ(error, "the programme register holds 13 bytes instead of 14: not the Divali layout");

  Bytes other_day = DIVALI_H_0133;
  other_day[7] = 0x05;
  EXPECT_FALSE(splice_programme_day(other_day, parsed("thu"), error).has_value()) << "the partner record is checked";
  EXPECT_EQ(error, "the programme register does not hold fri where the Divali layout has it");

  EXPECT_FALSE(splice_programme_day(Bytes{}, parsed("thu"), error).has_value()) << "an empty answer";
}

// === The write payload ===

TEST(HeatingProgrammeWrite, ThePayloadIsTheWriteHeaderThenTheWholeValue) {
  const Bytes payload = encode_programme_register_write(0x33, DIVALI_H_0133);
  Bytes expected = {0x0C, 0x61, 0x01, 0x33};
  expected.insert(expected.end(), DIVALI_H_0133.begin(), DIVALI_H_0133.end());
  EXPECT_EQ(payload, expected);
  EXPECT_EQ(encode_programme_register_write(0x34, DIVALI_H_0134).size(), 20U) << "the longest write fits in a frame";
}

TEST(HeatingProgrammeWrite, AValueThatDoesNotFitOneFrameBuildsNothing) {
  EXPECT_TRUE(encode_programme_register_write(0x33, Bytes(20, 0x00)).empty());
  EXPECT_TRUE(encode_programme_register_write(0x33, Bytes{}).empty());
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

// === The value of the diagnostic probe_programme_record ===

namespace {

/// The register and day a probe value names; the register is 0 and the day nullopt when the value is refused.
struct ProbeTarget {
  uint8_t register_low{0};
  std::optional<ProgrammeDay> day;
  std::string error;
};

ProbeTarget probe_target(const std::string &text) {
  ProbeTarget target;
  target.day = parse_programme_record_probe(text, target.register_low, target.error);
  return target;
}

constexpr const char *RECORD_REGISTER_ERROR =
    "the value must start with the register to write: 0x1E, or the day's own register for tue (0x32), thu (0x33) or "
    "sat (0x34)";

}  // namespace

TEST(HeatingProgrammeRecordProbe, TheRegisterComesFirstAsItsOwnByteOrInFull) {
  for (const char *text : {"0x33 thu 07:00-08:00", "0X0133 THU 07:00-08:00", "0x133, thu 07:00-08:00"}) {
    const ProbeTarget target = probe_target(text);
    ASSERT_TRUE(target.day.has_value()) << text << ": " << target.error;
    EXPECT_EQ(target.register_low, 0x33) << text;
    EXPECT_EQ(*target.day, parsed("thu 07:00-08:00")) << text;
  }
}

TEST(HeatingProgrammeRecordProbe, ARecordGoesTo011EOrToItsOwnRegisterOnlyWhereItOpensIt) {
  for (const char *text : {"0x1E mon", "0x011e sun 09:00-10:00", "0x32 tue", "0x33 thu", "0x34 sat 22:00-24:00"}) {
    const ProbeTarget target = probe_target(text);
    EXPECT_TRUE(target.day.has_value()) << text << ": " << target.error;
  }
  // Monday follows six bytes in 0x0131, and Wednesday, Friday and Sunday follow another day's record.
  for (const char *text : {"0x31 mon", "0x32 wed", "0x33 fri", "0x34 sun", "0x34 thu", "0x19 thu", "0x0033 thu",
                           "0x10133 thu", "33 thu", "0x thu", "0xZZ thu", "0x-1 thu", "thu", ""}) {
    const ProbeTarget target = probe_target(text);
    EXPECT_FALSE(target.day.has_value()) << text;
    EXPECT_EQ(target.error, RECORD_REGISTER_ERROR) << text;
  }
}

TEST(HeatingProgrammeRecordProbe, TheDayIsReadAsSetProgrammeDayReadsIt) {
  EXPECT_EQ(probe_target("0x33").error, refusal(""));
  EXPECT_EQ(probe_target("0x33 thu 07:15-08:00").error, refusal("thu 07:15-08:00"));
  EXPECT_EQ(probe_target("0x33 thu 06:00-07:00 08:00-09:00 10:00-11:00 12:00-13:00").error,
            refusal("thu 06:00-07:00 08:00-09:00 10:00-11:00 12:00-13:00"));
}
