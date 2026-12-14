# ADR 0172: A Divali's programme day is read through register 0x011E by its day

<!-- doxygen-label: adr0172 -->

**Status:** Accepted, amends [ADR 0171](0171-a-divalis-programme-day-is-written-through-register-0x011e.md) · **Recorded:** 2026-12

## Context

[ADR 0171](0171-a-divalis-programme-day-is-written-through-register-0x011e.md) checks and reads back a written day in
the day's own register (`0x0131` to `0x0134`). That needs the Divali layout of those registers: 13, 14, 14 and 16
bytes, two days per register, and 6 header bytes before Monday in `0x0131`. One of those header bytes changes on its
own, with no write. ADR 0171 also says that a read of `0x011E` answers Monday's record whatever was written; those
reads sent no parameter.

The hub's frame log (build flag `IOHOME_FRAME_LOG`) recorded the vendor's Cozytouch bridge talking to the same
radiators. In each poll round the bridge reads all seven days of every radiator as `0C 60 01 1E <day>`. The day is a
one-byte parameter after the register number: `00` for Monday to `06` for Sunday. The radiator answers `0C 60 01 1E`
followed by that day's 7-byte record. Answers were recorded from a Divali H for Monday, Saturday and Sunday, and from
a Divali V for Wednesday. Each record started with the day asked for, followed by that day's comfort periods in the
record layout of ADR 0170. An empty Saturday answered `05 00 00 00 00 00 00`.

The vendor app's programme edits on the Divali H were writes `0C 61 01 1E 03 0E 10 00 00 00 00` (Thursday 07:00-08:00
added) and `0C 61 01 1E 03 00 00 00 00 00 00` (period removed). These are byte for byte the payload that
`set_programme_day` already sends (ADR 0171 decision 1). A later bridge read of Thursday answered
`03 00 00 00 00 00 00`.

A read of `0x011E` with no parameter answers a day that the hub does not choose: usually Monday, once Saturday on the
Divali H and once Tuesday on the Divali V. So the read-back of `0x011E` cannot show the day written unless the read
names the day.

## Decision

1. **`set_programme_day` reads the day through `0x011E`, with the day as the parameter.** The action sends
   `0C 60 01 1E <day>` before the write and again after it, as the vendor bridge reads it. This reverses ADR 0171,
   which said that the action never reads `0x011E`. The action no longer reads `0x0131` to `0x0134`. Their layout is
   still described in ADR 0170, but it is no longer in the code.
2. **An answer must be the day's record.** The value of the answer, after the 4 echoed header bytes, must be exactly
   7 bytes and must start with the day asked for. Otherwise nothing is written, and the result says why, for example:
   - `the programme read for thu holds 6 bytes instead of 7: not the Divali layout; nothing was written`;
   - `the programme read for thu answers another day's record: not the Divali layout; nothing was written`.
3. **The write is verified only when the read-back equals the record written.** The read-back is the day read above,
   and `success` and `verified` are true only when its 7-byte value equals the record sent. Up to 3 writes are made,
   each followed by a read-back, as in ADR 0170 decision 4. The messages are:
   - success, unchanged in form: `programme thu 07:00-08:00 written and read back: [03 0E 10 00 00 00 00]`;
   - no match after 3 writes: `the read-back of 0x011E shows [03 00 00 00 00 00 00] instead of the record [03 0E 10 00 00 00 00] (3 writes)`.
4. **Frames per call stay four** when the first write is verified: the model name read (`0x0119`), the day read, the
   record write and the day read back. The model gate (Divali only), the towel-dryer refusal and the rule that a
   write refused with an error reply is not sent again are unchanged.
5. **Code.** A new overload, `encode_private_register_read(reg_hi, reg_lo, parameter, out)` in
   `proto_private_registers.h`, builds `0C 60 <hi> <lo> <parameter>`. Its direction byte is the read constant for
   every input, so the read-only guarantee of the probes holds. `HeaterController::read_private_register()` takes an
   optional `parameter`; every other read passes none. `programme_day_record()` in `device_heating_programme.h` checks
   an answer to a read of `0x011E` instead of a register value. `programme_day_layout()` and `ProgrammeDayLayout` are
   removed.

This replaces ADR 0171 decisions 2 and 3. Decision 1 of ADR 0171, the write of the record to `0x011E`, stands.

## Consequences

- The read-back no longer depends on register sizes, on offsets, or on the header byte of `0x0131` that moves on its
  own.
- The hub reads the programme the way the vendor bridge reads it. A read of the whole week would be seven reads of
  `0x011E`, one per day. That read is not built yet.
- The parameterised read of `0x011E` is seen only in the vendor bridge's frames, on one Divali H and one Divali V.
  The hub has not sent it yet.
- A write of a record that the day already holds is verified even if the radiator ignored it, as ADR 0171 notes. The
  read-back cannot tell the two apart.
- The radio cost, on the success path, is four frames: a model read, a day read, the write and a read-back. Each retry
  adds a write and a read-back, up to 3 writes.
- Not yet run by the hub on hardware. The next flash must run `set_programme_day` once on a Divali and check the
  result message.
