# ADR 0160: A heater's programme setpoints get sensors and are read again after a write

<!-- doxygen-label: adr0160 -->

**Status:** Accepted, amends [ADR 0094](0094-a-towel-dryer-target-in-a-comfort-period-changes-the-comfort-temperature.md) · **Recorded:** 2026-12

## Context

While a register heater runs its weekly programme (`PROG`), the climate card's target is the temperature in force
(`0x012A` on a radiator, `0x0137` on a towel dryer). Two setpoints behind it had no entity:

- the comfort setpoint (`0x0103`), which every poll reads, but which the card shows only in `heat`;
- the temporary override (`0x011D`, `0` while none runs), which only the read-back of a write read.

Two kinds of write also left the stored temperature in force as it was until the post-write poll, 45 s later:

- A target set in a comfort period is written to the comfort setpoint
  ([ADR 0094](0094-a-towel-dryer-target-in-a-comfort-period-changes-the-comfort-temperature.md)). Its read-back reads
  `0x0103`, and `in_force_from_override_read()` carries the temperature in force along with the read-back of an
  override only.
- The `heating_control` action's `set_comfort_setpoint` and `set_derogated_setpoint` (`0` ends an override) are one
  send each, with no read.

## Decision

1. **Two opt-in sensors, under a new capability `DeviceFeature::PROGRAMME_SETPOINTS`.** The capability is on the three
   register-heater rows that have a programme: the radiator (`electrical_heater`, subtype 1, no model),
   `io_model: towel_dryer` and `io_model: heater_with_light`.
   - `comfort_setpoint:` (`DeviceReading::COMFORT_SETPOINT`) is derived from `DeviceReading::SETPOINT`, which every
     poll reads. It adds no exchange. `read_programme`
     ([ADR 0159](0159-a-divalis-programme-is-read-as-a-whole-and-reported-as-json.md)) now stores the comfort
     setpoint it reads in `DeviceReading::SETPOINT` too.
   - `derogated_setpoint:` (`DeviceReading::DEROGATED_SETPOINT`) reads `0x011D`. The new flag
     `RegisterSource::only_while_programme_active` makes `heating_register_due()` ask for it only while
     `programme_period_active()` holds. `clear_inactive_programme_reading()` drops it with the temperature in force
     once the programme stops, so the sensor has no state in any other mode.
   - Both are sensors in °C with one decimal, device class `temperature`, state class `measurement`. The row of
     `0x011D`, which no poll read before, moves under the capability: the three kinds whose profile has the override
     register all have it.
2. **A comfort read-back while the programme runs carries the temperature in force along.**
   `in_force_from_read_back()` extends `in_force_from_override_read()`. After a planned write, a read-back of `0x0103`
   while the programme runs stores the same value as the temperature in force, once the heater has reported a
   temperature in force and unless its window sensor reports an open window. The planned write goes to `0x0103` in a
   comfort period only, where ADR 0094 has the temperature in force equal to the comfort setpoint. An open window may
   hold another temperature, so there the next poll shows it.
3. **An acknowledged `heating_control` setpoint write reads again what it changed.**
   `ManagementActions::refresh_after_setpoint_write_()` runs after an acknowledged `set_comfort_setpoint` or
   `set_derogated_setpoint`. It reads the comfort setpoint again after `set_comfort_setpoint`, once the heater has
   reported it. While the programme runs, it also reads the override after `set_derogated_setpoint` when a
   `derogated_setpoint:` sensor asks for it, and then the temperature in force, once the heater has reported one. The
   post-write poll still runs.
4. **A climate write that starts the programme also reads the override.** The sensor of `0x011D` has no value
   outside the programme, so after a mode or preset write whose read-back shows the programme running,
   `HeaterController::show_temperature_in_force_after_write_()` reads the override once, after the temperature in
   force, when a `derogated_setpoint:` sensor asks for it. Without it the sensor waited for the post-write poll, 45 s
   later, and a home automation could not tell an override from a comfort period held by the heater meanwhile.

## Consequences

- A home automation can show a heater's comfort setpoint and running override beside the card's temperature in
  force. `comfort_setpoint:` costs no exchange. `derogated_setpoint:` costs one read per poll while the programme
  runs, and none in any other mode.
- An override ended with `set_derogated_setpoint` `0`, or a comfort setpoint changed through the action, shows on the
  card a moment after the acknowledgement instead of 45 s later. On an Atlantic Divali in an eco period, a read of
  `0x012A` about a second after an acknowledged `set_derogated_setpoint` `0` already held the eco temperature.
- Such a write is followed by up to three reads. A climate write that starts the programme is followed by one more
  read when a `derogated_setpoint:` sensor is configured.
- Experimental: the two sensors and the reads after a write have not run on a heater yet. They read registers the
  hub already reads (`0x0103`, `0x012A`, `0x0137`) or reads back after a write (`0x011D`).
- Tests: `tests/proto/device_readings_test.cpp`, `tests/proto/device_features_test.cpp`,
  `tests/sync/device_features_sync_test.cpp`, `tests/hub/heater_poll_test.cpp`,
  `tests/hub/heater_climate_write_test.cpp`, `tests/proto/heating_write_plan_test.cpp`,
  `tests/hub/heating_control_pin_test.cpp` and `tests/python/run_tests.py`.
