# ADR 0153: A Divali's weekly programme and eco setback are written and read back

<!-- doxygen-label: adr0153 -->

**Status:** Accepted, amends [ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md) and [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md); decision 3 and the diagnostic amended by [ADR 0154](0154-a-divalis-programme-day-is-written-through-register-0x011e.md) · **Recorded:** 2026-12

## Context

An Atlantic Divali radiator runs a weekly programme of comfort periods and heats an eco period below the comfort
setpoint by a setback. Both are set on its display. The hub could read the registers that hold them but had no way to
write them. The evidence that stands in this repository comes from two Divali radiators (register `0x0119` reports
"Divali H" and "Divali V"), each register compared with what the display showed:

- **The programme.** It sits in registers `0x0131` to `0x0134`. A day is a 7-byte record
  `<day> <start1> <end1> <start2> <end2> <start3> <end3>`. Day 0 is Monday. Times count half hours since midnight, and
  `00 00` is an empty period. Monday with comfort 05:30-06:00 reads `00 0B 0C 00 00 00 00`; Sunday 09:00-10:00 reads
  `06 12 14 00 00 00 00`. The display offers at most 3 comfort periods a day, set to the half hour.
- **The layout.** `0x0131` holds 13 bytes: 6 header bytes `00 00 00 01 00 00`, never seen to change, then Monday's
  record. `0x0132` holds Tuesday then Wednesday (14 bytes). `0x0133` holds Thursday then Friday (14 bytes). `0x0134`
  holds Saturday, Sunday and 2 more bytes (16 bytes), which read `00 00` while the radiator follows its internal
  programme and `00 01` under external control. Monday's record also reads in `0x011E`.
- **The eco setback.** Register `0x0104` reads `14 00` (2.0) with the display at -2.0, `32 00` (5.0) at -5.0 and `5A 00`
  (9.0) at -9.0. The value is tenths of a kelvin in 2 bytes, little-endian. The display offers -2.0 to -9.0 in steps of
  0.5. In an eco period the temperature in force (`0x012A`) equals the comfort setpoint minus the setback
  (16.5 = 21.5 - 5.0; 12.5 = 21.5 - 9.0).
- **Another model.** An Atlantic Adelis towel dryer (corpus capture `atlantic_adelis_probe_register_01_sweep`) holds
  registers at the same numbers, but its programme times were taken to be quarter hours, a layout that is not the
  Divali's. Its eco setback `0x0104` reads `23 00` (3.5).
- **Not known yet.** No write by the hub has been tried on hardware; field trials follow. It is unknown whether the
  radiator accepts these writes and keeps them, whether it updates Monday's copy in `0x011E` when `0x0131` is written
  (the hub does not write `0x011E`), how it stores an end of 24:00 (the hub writes half hour 48, `0x30`), and what the 6
  header bytes of `0x0131` mean.

Three existing decisions stand in the way. A write is a user's request that a later read of the climate entity confirms
([ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md)), which leaves the action without a result
it can trust. A register value is one number, written through the register table's row and judged by one rule
([ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md)); a day of the programme is seven
bytes inside a register of 13 to 16 and fits no row. And the programme layout is known for the Divali alone, so a write
to another model could damage what it holds.

## Decision

1. **Two typed functions in the existing action, no raw register write.** The `heating_control` action gains
   `set_eco_setback` and `set_programme_day`. `set_eco_setback` is a register row: `0x0104` becomes read/write in the
   register table with its range and a refusal predicate for the step, and it is judged by the row's one rule as
   [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md) says. `set_programme_day` is named
   after the programme, not a register, and has its own path, `HeaterController::write_programme_day()`, outside the
   register table. This is the exception [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)
   made for the clock: a multi-byte value that fits no row. Its layout and encoding live in `proto_heating_programme.h`
   and `proto_heating_programme.cpp`.
2. **The programme layout is the Divali's only, checked three ways before any write.** The hub reads the model name
   register `0x0119` and writes nothing unless the name starts with "Divali" (case-insensitive). It then reads the
   day's register and checks its size. Last, it checks that every record in it starts with its own day byte. A towel
   dryer (`io_model: towel_dryer`) and a heater commanded with heating levels are refused before anything is sent. A
   register heater of an unknown model costs one read of `0x0119` and nothing is written; the message names the model
   it reported. A register of the wrong size is refused with `the programme register holds N bytes instead of M: not
   the Divali layout`, and a record with the wrong day byte with `… does not hold <day> where the Divali layout has it`.
3. **Read-modify-write of the whole register.** The hub replaces only the requested day's 7-byte record and writes the
   whole register back with every other byte as read. The 6 header bytes, the 2 trailing bytes of `0x0134` and the
   other day's records are not interpreted: their meaning is unknown, so they are written back as read. The value is a
   day (`mon` to `sun`) and 0 to 3 comfort periods `HH:MM-HH:MM` on the hour or half hour; `24:00` is allowed as an end
   only. Periods are sorted, and overlapping or touching ones are refused. A day with no period clears that day.
4. **Read back after each write, read echoes only; up to 3 writes.** A new row flag, `action_reads_back`, marks a
   register whose action writes through the usual register write (`send_heating_command()`) and then reads the register
   back (`HeaterController::write_heating_register_verified()`). The programme path does the same. Only the echo of a
   read counts: a reply whose direction byte is the read's `0x60`. A copy of the write's acknowledgement (`0x61`) never
   counts, because a late copy of the acknowledgement carries the written bytes without showing that the radiator kept
   them. A write that is not acknowledged, or whose read-back is silent or differs, is sent again, 3 writes at most
   (`VERIFIED_WRITE_ATTEMPTS`). The action's result has `success` and `verified` true only for a read-back that equals
   what was written; otherwise the last failure is reported with the number of writes. This amends
   [ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md), where a write is confirmed by the
   climate entity's later read: here the action confirms its own write. Every other `heating_control` function keeps
   `verified` false (acknowledgement only).
5. **The eco setback's range and step are the display's.** The value is kelvin from 2.0 to 9.0 in steps of 0.5. A value
   between two steps is refused, not rounded, with `setback must be between 2.0 and 9.0 in steps of 0.5`, so the
   radiator never holds a number the caller did not ask for.

## Field results

Field trial on 2026-12-06, on an Atlantic Divali H (`0x0119` reads "Divali H"), with a gateway built from this ADR.

- `set_eco_setback` 2.0, 2.5, then 2.0 was written, read back (`verified: true`) and shown on the display as
  -2.0, -2.5 and -2.0 °C.
- Every write of the whole programme register `0x0133` (14 bytes, decision 3) was answered at once with
  `CMD_ERROR_RESP` result `0x80` (`COMMAND_REJECTED`), with no authentication challenge, in PROG, BASIC and external
  pilot modes. Decision 3 therefore cannot write the programme on that model.
- A write the device refuses with an error reply is not sent again. The verified write returns
  `VerifiedWriteOutcome::REJECTED`, and the message names the code: `the device refused the programme write
  (result 0x80 COMMAND_REJECTED)`.
- A temporary diagnostic, `probe_programme_record` in the `heating_control` action, runs only with
  `diagnostic_probes: true` ([ADR 0024](0024-diagnostic-probes-gated-and-isolated-from-the-status-decoder.md)). It writes
  one day's 7-byte record alone, once, to `0x011E`, or to the day's own register when that record opens it (`tue`
  `0x0132`, `thu` `0x0133`, `sat` `0x0134`). It reads the written register and the day's register before and after
  the write, whatever the outcome, and reports every value. `verified` is true only when the write was acknowledged
  and the day's register then holds what a whole-register write would have left.
  [ADR 0154](0154-a-divalis-programme-day-is-written-through-register-0x011e.md) records its results and removes it.
- The diagnostic is removed once the trials settle whether a Divali takes any programme write. If neither form is
  accepted, `set_programme_day` cannot write a Divali's programme, and the programme stays with the home
  automation's own scheduling.

## Consequences

- The action can set a Divali's programme and setback that before only its display could.
- A result says exactly what the radiator holds. The read-back bytes are in the success message, for example
  `programme thu 07:00-08:00 written and read back: [03 0E 10 00 00 00 00 04 00 00 00 00 00 00]`. A failing radio link
  shows as `… after 2 writes` or `… (3 writes)`.
- A write costs more radio time than before: a programme write is a model read, a register read, up to 3 writes and a
  read after each. That is the price of a result that can be trusted.
- A Home Assistant script that writes a week runs the function seven times, one per day. A failure on one day leaves
  the days before it written.
- The programme is not shown by any entity. Only the action's result tells what a day holds.
- Whole-register write-back risks overwriting a byte the hub did not understand with a stale value. The size and day
  byte checks catch a layout that differs; they do not catch a change between the read and the write.
- A towel dryer's programme stays unwritten until its layout is established.
- The functions are experimental until field trials confirm that the radiator accepts the writes and keeps them, and
  settle what it does with Monday's copy in `0x011E`, an end of 24:00 and the header bytes.
