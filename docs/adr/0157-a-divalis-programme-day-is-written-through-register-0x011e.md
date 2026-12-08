# ADR 0157: A Divali's programme day is written through register 0x011E and read back as its record

<!-- doxygen-label: adr0157 -->

**Status:** Accepted, amends [ADR 0156](0156-a-divalis-programme-and-eco-setback-are-written-and-read-back.md); amended by [ADR 0158](0158-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md) · **Recorded:** 2026-12

## Context

[ADR 0156](0156-a-divalis-programme-and-eco-setback-are-written-and-read-back.md) decision 3 wrote a day by
read-modify-write of the whole programme register. Its field results (2026-12-06) show that the radiator refuses every
such write with `CMD_ERROR_RESP` result `0x80` (`COMMAND_REJECTED`). ADR 0156 then added a temporary diagnostic,
`probe_programme_record`, to look for a write that the radiator accepts.

The facts below all come from one Atlantic Divali H, whose model register `0x0119` reads "Divali H". Times are UTC.

- **The record alone, to its own register, is refused.** On 2026-12-06 at 23:08Z, the diagnostic wrote Thursday
  07:00-08:00 as the 7-byte record alone (`03 0E 10 00 00 00 00`) to `0x0133`, twice. Both writes were refused with
  `0x80 COMMAND_REJECTED`, and `0x0133` stayed unchanged.
- **The record written to `0x011E` is accepted and filed by its day byte.** At 23:09Z, the same record was written
  to `0x011E` and acknowledged. `0x0133` then read `03 0E 10 00 00 00 00 04 00 00 00 00 00 00`: Thursday in its
  place and Friday unchanged. The display showed Thursday's comfort period from 07:00 to 08:00. `0x011E` read back
  unchanged: `00 08 0C 00 00 00 00`, Monday's record.
- **The second day of a register, 3 periods and 24:00.** At 23:15Z, Friday 06:00-07:00 12:00-13:00 22:00-24:00 was
  written to `0x011E` and acknowledged. `0x0133` read `03 0E 10 00 00 00 00 04 0C 0E 18 1A 2C 30`: Friday is written
  in place, Thursday is unchanged, and the end 24:00 is stored as half hour 48 (`0x30`) and reads back as such. The
  display showed the 3 periods.
- **Put back.** At 23:17Z, Thursday and Friday were written back empty through `0x011E`, and `0x0133` returned to
  its original value.
- **Monday.** On 2026-12-07 at 22:22Z, Monday 04:00-06:00 (`00 08 0C 00 00 00 00`) was written through `0x011E`,
  acknowledged, and read back in `0x0131`.
- **What `0x011E` reads.** On 2026-12-08, `0x011E` was read four times: while the display showed Wednesday, then
  Friday, then Wednesday being edited, then no menu. Each read returned Monday's record `00 08 0C 00 00 00 00`. A read
  of `0x011E` does not show the day last written, nor the day on the display. These four reads sent no parameter:
  a read without a parameter answers a day the hub does not choose. [ADR 0158](0158-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md)
  shows that a read takes the day as a parameter and answers that day's record.
- **A header byte of `0x0131` changes on its own.** ADR 0156 says that the 6 header bytes `00 00 00 01 00 00` were
  never seen to change. The fourth byte reads `00` or `01` from one read to the next on the same radiator, with no
  write. It seems to follow the presence register `0x0110`, with a delay: 10 of 13 reads that have both agree, and the
  3 others came right after someone arrived or left. This is a hypothesis, not established.
- **An open question.** Monday's record held 04:00-06:00 until 2026-12-06 at 23:17Z. It was found empty on
  2026-12-07 at 21:39Z. Nobody changed it on the display, and the hub wrote nothing to the programme in between. The
  cause is unknown. One hypothesis is that the last write to `0x011E` (Friday empty, at 23:17:40Z) was later applied
  to Monday as well. On 2026-12-08, at midnight, a change from BASIC to PROG and a change from Off to PROG left Monday
  intact. A field trial will test the hypothesis with this function: write Friday as it already is, then read Monday
  at once, an hour later and the next morning.

## Options considered

1. **What the read-back compares.**
   - Option (a): compare the whole register with the value read before the write, the day's record spliced in. It
     fails whenever the header byte of `0x0131` moves between the two reads. On 2026-12-08 that byte went from `01`
     to `00` within about two minutes, with no write, so it can move between a read and its read-back.
   - Option (b), chosen: compare only the day's 7 bytes, at the day's place in the layout.
2. **Whether to keep the diagnostic.** It was kept until the trials settled which write the radiator accepts. They
   have, so it is removed rather than kept as a second way to write the programme.

## Decision

1. **The day is written as its record to `0x011E`.** `set_programme_day` sends the 7-byte record
   `<day> <start1> <end1> <start2> <end2> <start3> <end3>` to `0x011E`, as an 11-byte payload: `0C 61 01 1E` and the
   record. For example, `mon 04:00-06:00` is sent as `0C 61 01 1E 00 08 0C 00 00 00 00`. The radiator files the record
   in the day's own register, by its first byte. The hub never writes `0x0131` to `0x0134`. This replaces ADR 0156
   decision 3, the read-modify-write of the whole register.
2. **The checks before the write are those of ADR 0156 decision 2, unchanged.** The model name must start with
   "Divali". The day's register is read, and its size and every day byte must match the Divali layout. Otherwise
   nothing is written. The same layout check finds the day's record in the read-back.
3. **The read-back is the day's own register, and only the day's record counts.** After the write, the hub reads the
   day's register (`0x0131` to `0x0134`), not `0x011E`. `success` and `verified` are true only when the 7 bytes at the
   day's place equal the record written. The 6 header bytes of `0x0131`, the other day's record in the same register
   and the 2 trailing bytes of `0x0134` are not compared. Everything else in ADR 0156 decision 4 stands: only a read
   echo counts, up to 3 writes, and a refusal is not sent again. The messages are:
   - success: `programme thu 07:00-08:00 written and read back: [03 0E 10 00 00 00 00 04 00 00 00 00 00 00]`, the
     whole register as read back;
   - record missing after 3 writes: `the read-back of 0x0133 shows [03 00 00 00 00 00 00 04 00 00 00 00 00 00]
     without the record [03 0E 10 00 00 00 00] (3 writes)`. A read-back without the Divali layout gets the same
     message;
   - silent read-back: `the programme write was acknowledged but its read-back got no answer`;
   - refusal: `the device refused the programme write (result 0x80 COMMAND_REJECTED)`, unchanged.

   [ADR 0158](0158-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md) replaces this read-back. The
   read-back becomes a read of `0x011E` by its day (`0C 60 01 1E <day>`), which answers that day's 7-byte record.
   The messages above are those of this ADR; ADR 0158 gives the ones in use from then on.
4. **The diagnostic `probe_programme_record` is removed.** `diagnostic_probes: true` enables no `heating_control`
   function any more. The name now gets the answer `unknown heating function 'probe_programme_record'`, as any
   unknown function does. In code, `HeaterController::probe_programme_record()`, `parse_programme_record_probe()` and
   `splice_programme_day()` are removed. `programme_day_record()` and `encode_programme_day_write()` in
   `proto_heating_programme.h` replace `splice_programme_day()` and `encode_programme_register_write()`.

## Consequences

- The hub sends only the 7 bytes it means. The header, the other day's record and the trailing bytes are never
  written. The risk named in ADR 0156, of writing back a stale byte, no longer applies.
- The write relies on the radiator filing the record by its day byte. This was seen on one Divali H only; a Divali V
  has not been tried.
- A write of a record that the day already holds is verified even if the radiator ignored it. The read-back cannot
  tell the two apart.
- The bytes around the record are not checked after the write, so a write that changed them would go unseen. The
  success message shows the whole register as read back, so a reader can see them.
- The read-back of this ADR reads the day's own register, not `0x011E`. [ADR 0158](0158-a-divalis-programme-day-is-read-through-register-0x011e-by-its-day.md)
  replaces it with a read of `0x011E` by the day, which the action now makes before and after the write.
- The cause of the empty Monday is not known. `set_programme_day` stays experimental until the field trial above
  settles it.
- The radio cost is the same as in ADR 0156: a model read, a register read, then up to 3 writes, each with a read.
