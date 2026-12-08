/// @file heating_programme_test.cpp
/// @brief The weekly programme of an Atlantic Divali (proto_heating_programme.h): the text of `set_programme_day` and
/// its refusals, a day's record, the record in the answer to a read of 0x011E, the write payload, and what
/// `read_programme` reports.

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

/// Answers of the Bureau's Divali H to reads of 0x011E on 2026-12-08, after the four header bytes: Monday
/// 04:00-06:00, an empty Saturday and Sunday 09:00-10:00.
const Bytes MONDAY_READ = {0x00, 0x08, 0x0C, 0x00, 0x00, 0x00, 0x00};
const Bytes SATURDAY_READ = {0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const Bytes SUNDAY_READ = {0x06, 0x12, 0x14, 0x00, 0x00, 0x00, 0x00};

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

// === A day's record, and the record a read of the day answers ===

TEST(HeatingProgrammeRecord, ARecordIsTheDayThenAStartAndAnEndPerPeriod) {
  EXPECT_EQ(encode_programme_day(parsed("tue 10:30-11:30 13:00-16:00")),
            (Record{0x01, 0x15, 0x17, 0x1A, 0x20, 0x00, 0x00}))
      << "the Tuesday a Divali H showed as 10:30-11:30 and 13:00-16:00";
}

TEST(HeatingProgrammeRecordIn, TheAnswerToAReadOfTheDayIsItsRecord) {
  EXPECT_EQ(record_of(MONDAY_READ, 0), (Record{0x00, 0x08, 0x0C, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(record_of(SATURDAY_READ, 5), (Record{0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(record_of(SUNDAY_READ, 6), (Record{0x06, 0x12, 0x14, 0x00, 0x00, 0x00, 0x00}));
}

TEST(HeatingProgrammeRecordIn, AnAnswerThatIsNotTheDaysRecordIsNeverTakenForIt) {
  std::string error;
  const Bytes too_short(MONDAY_READ.begin(), MONDAY_READ.end() - 1);
  EXPECT_FALSE(programme_day_record(too_short, 0, error).has_value());
  EXPECT_EQ(error, "the programme read for mon holds 6 bytes instead of 7: not the Divali layout");

  Bytes too_long = MONDAY_READ;
  too_long.push_back(0x00);
  EXPECT_FALSE(programme_day_record(too_long, 0, error).has_value()) << "a register value, not a record";

  EXPECT_FALSE(programme_day_record(SUNDAY_READ, 5, error).has_value()) << "Sunday's record for Saturday";
  EXPECT_EQ(error, "the programme read for sat answers another day's record: not the Divali layout");

  EXPECT_FALSE(programme_day_record(Bytes{}, 0, error).has_value()) << "an empty answer";
  EXPECT_FALSE(programme_day_record(MONDAY_READ, PROGRAMME_DAY_COUNT, error).has_value()) << "no eighth day";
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

// === What a read of the programme reports (ADR 0156) ===

namespace {

/// The Bureau's programme as read on 2026-12-08: Monday 04:00-06:00, Sunday 09:00-10:00, the other days empty; an eco
/// setback of 3.5 K and a comfort setpoint of 19.0 °C.
ProgrammeReading bureau_reading() {
  ProgrammeReading reading;
  for (uint8_t day = 0; day < PROGRAMME_DAY_COUNT; day++)
    reading.days[day].day = day;
  reading.days[0] = decode_programme_day(record_of(MONDAY_READ, 0));
  reading.days[6] = decode_programme_day(record_of(SUNDAY_READ, 6));
  reading.eco_setback_k = 3.5F;
  reading.comfort_setpoint_c = 19.0F;
  return reading;
}

}  // namespace

TEST(HeatingProgrammeRead, ARecordDecodesToTheDayItsBytesHold) {
  EXPECT_EQ(decode_programme_day(record_of(MONDAY_READ, 0)), parsed("mon 04:00-06:00"));
  EXPECT_EQ(decode_programme_day(record_of(SATURDAY_READ, 5)), parsed("sat"));
  EXPECT_EQ(decode_programme_day(Record{0x01, 0x15, 0x17, 0x1A, 0x20, 0x00, 0x00}),
            parsed("tue 10:30-11:30 13:00-16:00"));
  EXPECT_EQ(decode_programme_day(Record{0x04, 0x0A, 0x2E, 0x00, 0x00, 0x2A, 0x30}).periods[2],
            (ProgrammePeriod{0x2A, 0x30}))
      << "the periods stay in the record's order, unchecked";
}

TEST(HeatingProgrammeRead, EachDayHasTheNameTheActionGivesIt) {
  EXPECT_STREQ(programme_day_name(0), "mon");
  EXPECT_STREQ(programme_day_name(6), "sun");
  EXPECT_STREQ(programme_day_name(PROGRAMME_DAY_COUNT), "?");
}

TEST(HeatingProgrammeRead, TheMessageListsTheDaysThenTheSetbackAndTheComfortSetpoint) {
  EXPECT_EQ(format_programme_reading(bureau_reading()),
            "mon 04:00-06:00; tue; wed; thu; fri; sat; sun 09:00-10:00; eco_setback 3.5; comfort_setpoint 19.0");
}

TEST(HeatingProgrammeRead, TheProgrammeFieldIsOneJsonObject) {
  EXPECT_EQ(programme_reading_json(bureau_reading()),
            R"({"mon":["04:00-06:00"],"tue":[],"wed":[],"thu":[],"fri":[],"sat":[],"sun":["09:00-10:00"],)"
            R"("eco_setback":3.5,"comfort_setpoint":19.0})");

  ProgrammeReading full = bureau_reading();
  full.days[2] = parsed("wed 05:00-09:00 12:00-13:30 17:00-24:00");
  EXPECT_NE(programme_reading_json(full).find(R"("wed":["05:00-09:00","12:00-13:30","17:00-24:00"])"),
            std::string::npos)
      << "three periods, comma-separated";
}

TEST(HeatingProgrammeModel, OnlyADivaliHasThisLayout) {
  EXPECT_TRUE(is_divali_model_name("Divali H"));
  EXPECT_TRUE(is_divali_model_name("Divali V"));
  EXPECT_TRUE(is_divali_model_name("DIVALI"));
  EXPECT_FALSE(is_divali_model_name("ADELIS 2 DIGIT"));
  EXPECT_FALSE(is_divali_model_name("Divo"));
  EXPECT_FALSE(is_divali_model_name(""));
}
