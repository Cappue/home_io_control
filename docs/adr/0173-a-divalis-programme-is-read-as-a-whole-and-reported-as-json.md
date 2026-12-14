# ADR 0173: A Divali's programme is read as a whole and reported as JSON

<!-- doxygen-label: adr0173 -->

**Status:** Accepted · **Recorded:** 2026-12

## Context

[ADR 0170](0170-a-divalis-programme-and-eco-setback-are-written-and-read-back.md) and
[ADR 0172](0172-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md) write one day of a Divali's
programme and read that day back, but only to check the write. `set_programme_day` never reads the programme as a
whole. A home automation that drives a Divali in PROG cannot show the programme the radiator runs. The action-result
event carries only a human-readable `message`, which a listener would have to parse.

The vendor bridge reads the programme day by day, as `0C 60 01 1E <day>`, and the radiator answers with that day's
7-byte record ([ADR 0172](0172-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md)). The eco
setback is register `0x0104` ([ADR 0170](0170-a-divalis-programme-and-eco-setback-are-written-and-read-back.md)). The
comfort setpoint is register `0x0103`. Outside the comfort periods the radiator heats at the comfort setpoint minus
the setback.

## Decision

1. **`heating_control` gains `read_programme`, a read of the whole programme.** The function name is the constant
   `PROGRAMME_READ_FUNCTION` in `device_heating_programme.h`. Like `set_programme_day`, it has its own path outside
   the register table, and its value is ignored. It passes the same gates as a programme write: a climate device, a
   register heater, not a towel dryer, and a model name starting with "Divali", read from `0x0119`. Its refusals end
   with "nothing was read" instead of "nothing was written". `programme_device_refusal()` in `management_actions.cpp`
   and `HeaterController::programme_refusal_()` take that ending as an argument.
2. **The read makes ten exchanges and writes nothing.** After the model name, it reads the seven days through
   `0x011E`, each by its day. Each answer is checked by `programme_day_record()`. It then reads the eco setback and
   the comfort setpoint (`HeaterController::read_programme()`, through `read_register_value_()`). The read stops at
   the first request that gets no answer, no value, or an answer that is not the day's record. It then reports no
   programme.
3. **The result.** `success` is true only when all ten reads succeeded. `verified` is false, because nothing was
   written. `message` is `programme read: ` followed by the seven days, each formatted as `set_programme_day` formats
   a day, separated by `; `, then `eco_setback 3.0; comfort_setpoint 20.0` (`format_programme_reading()`).
4. **A new optional event field, `programme`.** `EVENT_FIELD_PROGRAMME` in `hub_event_fields.h` carries
   `ManagementActionResult::programme`. The field is present only for a complete read. It holds one JSON object built
   by `programme_reading_json()`: a key per day, `mon` to `sun`, holds the comfort periods as `"HH:MM-HH:MM"` strings
   in the record's order. Unused periods (end 0) are left out, and a day with none holds an empty array. The object
   ends with `eco_setback` (kelvin) and `comfort_setpoint` (degrees Celsius), each with one decimal. For example:

   ```json
   {"mon":["06:30-08:00"],"tue":[],"wed":[],"thu":[],"fri":[],"sat":[],"sun":["10:00-11:00"],"eco_setback":3.0,"comfort_setpoint":20.0}
   ```

   The periods are reported as the radiator holds them: `decode_programme_day()` does not check them, so the reader
   judges them.

## Consequences

- A listener, such as Home Assistant, gets the whole programme and both temperatures from one event. It parses the
  `programme` field with `from_json` and needs no parsing of the message text.
- The read blocks the hub's loop for its ten exchanges, as every action does, each exchange in turn. The caller
  chooses when to read. The hub never reads the programme on its own and does not poll it.
- The JSON is a second rendering of the same reading as the message. Both come from one `ProgrammeReading`, so they
  cannot disagree.
- A period is reported as the radiator holds it. The hub does not check it, so the listener judges it.
- Tests: `tests/proto/device_heating_programme_test.cpp` (decode, day names, message, JSON),
  `tests/hub/heating_control_pin_test.cpp` (the ten frames in order, nothing written, a stop that names the first
  silent read, the refusals) and `tests/hub/hub_events_test.cpp` (the field present only with a programme).
- Not yet run on hardware.
