# Format findings

What real files show, compared with the published documentation.

Evidence so far: a read-only survey of one real library (581 MP3, 859 FLAC, 128 AIFF, 29 WAV, 21 M4A) from Serato DJ Pro 5.0.0, and one rekordbox 6.8.5 database holding 54 tracks and a single hot cue. No audio file or database was modified.

Status words: **confirmed** (matches the documentation), **differs** (real files win), **open** (not proven; the feature stays off).

## Serato

### Where cues live

- **Confirmed.** Serato DJ Pro 5's `master.sqlite` has no cue table. Cues are in the audio files.
- **Confirmed.** MP3: ID3 `GEOB` frames `Serato Markers_` and `Serato Markers2`.
- **Confirmed.** WAV: the same frames in a RIFF chunk named `id3 ` (lower case). Three files had one.
- **Confirmed.** FLAC: `SERATO_MARKERS_V2`, base64, wrapped. No `Markers_`.
- **Confirmed.** M4A: `----:com.serato.dj:markers` and `markersv2`.
- **Open.** AIFF: none of the 128 files carries a Serato tag, so the layout is unproven.
- Two FLAC files have an ID3 tag in front of the FLAC data. The reader handles it.
- One MP3 has both marker tags twice. Which one Serato uses is **open**; such files must not be written.

### `Serato Markers2`

- **Confirmed.** Header, entry layout, `CUE`, `LOOP`, `COLOR` and `BPMLOCK` fields.
- **Differs.** Serato 5 writes an undocumented `CUELOOP` entry: a hot cue that has a loop. Seen once.

  | Offset | Length | Meaning |
  | --- | --- | --- |
  | 0 | 1 | `00` |
  | 1 | 1 | slot index |
  | 2 | 4 | start, ms |
  | 6 | 4 | end, ms |
  | 10 | 1 | `00` |
  | 11 | 3 | RGB color |
  | 14 | n | name, null-terminated |

  The same file also has a `LOOP` entry with the same start and end. A reader that knows only `CUE` would treat this slot as empty.
- **Differs.** Positions are signed. One M4A has a cue at -15 ms.
- **Differs.** The decoded data does not always end in `00`: 140 FLAC, 24 MP3 and 2 M4A tags have no terminator.
- Highest cue slot seen: 8. Cue colors seen: `cc0000 cc8800 cccc00 00cc00 00cccc 0088cc 0000cc 8800cc cc00cc`.

### Encoding varies between writers

Every tag decodes, but no single encoder reproduces every tag:

| | Older writer | Newer writer |
| --- | --- | --- |
| Inner base64 | no `=`; sometimes one extra `A`, giving an invalid length | padded with `=` |
| Outer base64 (FLAC, M4A) | no `=`, no final linefeed | padded with `=`, ends with a linefeed |
| Last outer character | unused low bits are often random (365 of 742 FLAC) | clean |

The newer form appears almost only in files that also hold a `Serato Tempo Map` tag. That it belongs to Serato 5 is likely but not proven.

**Consequence:** unmodified tags survive byte for byte only if the original bytes are kept. DJSync must never re-encode a tag it did not change.

### `Serato Markers_`

- **Confirmed.** MP3 and WAV: 14 entries of 22 bytes, `serato32` positions and colors.
- **Confirmed.** Cues 1 to 5 matched `Markers2` in position and color in all 297 slots checked, so the priority rule could not be tested against a real disagreement.
- **Differs.** M4A uses 19-byte entries with plain integers:

  | Offset | Length | Meaning |
  | --- | --- | --- |
  | 0 | 4 | start, ms, signed; `ffffffff` if unset |
  | 4 | 4 | end, ms; `ffffffff` if unset |
  | 8 | 6 | `00 ff ff ff ff 00` |
  | 14 | 3 | RGB color |
  | 17 | 1 | type: 0 empty, 1 cue, 3 loop |
  | 18 | 1 | locked |

### M4A priming

Some M4A files also carry `primingoffset`, a base64 big-endian integer. Values seen: 2112 and 1088 samples. 2112 is the usual AAC encoder delay. How it affects cue positions is **open**.

## rekordbox 6.8.5

### Opening the database

- **Confirmed.** SQLCipher 4 defaults with the published key.
- **Confirmed.** `options.json` holds the real path under `db-path`.
- The journal mode is WAL here. One source reports rollback-journal mode for rekordbox 7.2.20, so both must be handled.

### Cue rows

- **Confirmed.** Hot cue A is `Kind` 1, `OutMsec` is -1, and `InFrame` is `floor(ms * 0.15)` (96945 gives 14541).
- A new, uncolored hot cue has `Color` -1. `ColorTableIndex`, `ActiveLoop`, `Comment`, `BeatLoopSize` and `CueMicrosec` are NULL.
- `usn` and `rb_local_usn` are NULL on the cue row itself.
- **Open.** `Kind` for D to H, colors, names, and moving or deleting a cue. These need the edit test below.

### FLAC cues need a file offset

**Differs.** The published notes mentions in-file offsets only for VBR and ABR MP3s. FLAC cues have them too, in `InPointSeekInfo`:

`4272128,11900257,4096`

1. first sample of the FLAC frame containing the cue (frame 1043 of 4096 samples)
2. byte offset of that frame, counted from the first audio frame (the bytes there are `ff f8`, a frame header)
3. block size

`OutPointSeekInfo` is `0,0,0` when there is no loop. This is one sample; writing cues to FLAC stays off until more rows agree.

### `contentCue`

- **Confirmed.** One row per track, all cues as a JSON array.
- **Differs.** When a track's last cue is removed, the row stays with `[]`. The published notes says to remove the row.
- `ID` equals the track's UUID (`ContentUUID`). `rb_cue_count` is NULL.
- The JSON leaves out fields that are NULL. Its timestamps look like `2026-12-16T07:05:54.428+00:00`; table columns use `2026-12-16 07:05:54.428 +00:00`.

### Counters

After one added cue, `djmdContent.rb_local_usn` was 4264 and `contentCue.rb_local_usn` was 4265, so the track row was numbered first. `localUpdateCount` stood at 4268. Exact increments per action are **open**.

## Timing

**Open.** The published rule comes from comparing Traktor with rekordbox. Neither source covers Serato or states a direction.

MP3 header types in the real library:

| Case | Header | Files |
| --- | --- | --- |
| A | no Xing or Info frame | 39 |
| B | no LAME tag, or Lavc/Lavf | 132 |
| C | LAME tag, bad CRC | 0 |
| D | LAME tag, valid CRC | 410 |

Case C does not occur in this library, so it can be tested only with a synthetic file.

### Timing test

`local/test-tracks` holds nine generated click tracks, one per format or header type, each with a marker click at exactly 10.000 s, and one copy of a real M4A. Placing a cue on that click in both programs gives the offset for each type directly.

## Still to measure

1. Timing offset per format and MP3 header type.
2. Row changes in `master.db` when a cue is added, moved, recolored, renamed and deleted.
3. `InMpegFrame` and `InMpegAbs` for VBR MP3, and whether CBR MP3s use them.
4. AIFF tag layout.
5. Whether `rekordboxAgent.exe` keeps the database open after rekordbox closes.
