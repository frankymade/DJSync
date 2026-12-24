# Format findings

What real files show, compared with the published documentation.

Evidence so far: a read-only survey of one real library (581 MP3, 859 FLAC, 128 AIFF, 29 WAV, 21 M4A) from Serato DJ Pro 5.0.0, one rekordbox 6.8.5 database, and a hand-run test with ten test tracks loaded into both programs (33 database snapshots, one per change). DJSync itself modified no audio file or database.

Status words: **confirmed** (matches the documentation), **differs** (real files win), **open** (not proven; the feature stays off).

## Serato

### Where cues live

- **Confirmed.** Serato DJ Pro 5's `master.sqlite` has no cue table. Cues are in the audio files.
- **Confirmed.** MP3: ID3 `GEOB` frames `Serato Markers_` and `Serato Markers2`.
- **Confirmed.** WAV: the same frames in a RIFF chunk named `id3 ` (lower case). Three files had one.
- **Confirmed.** FLAC: `SERATO_MARKERS_V2`, base64, wrapped. No `Markers_`.
- **Confirmed.** M4A: `----:com.serato.dj:markers` and `markersv2`.
- **Confirmed.** AIFF: an ID3v2.4 tag in a chunk named `ID3 ` (upper case), with the same `GEOB` frames and the 22-byte `Markers_` entries. Evidence is one file tagged by Serato 5; none of the 128 library files has a Serato tag.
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

### Files without Serato tags

Serato 5 adds both tags (FLAC: only `Markers2`). An empty `Markers_` has 14 entries, the first five of type 0 and nine of type 3, all positions unset, and a white track color. `Markers2` holds `COLOR` and `BPMLOCK`, `=` padding, and is filled to 470 bytes. MP3 and WAV get ID3v2.3, AIFF keeps ID3v2.4. DJSync writes the same bytes.

### Wrong extensions

128 files in the surveyed library are named `.wav` but contain AIFF. None has Serato tags, so whether Serato reads cues from them is **open** and DJSync refuses to write to them.

### M4A priming

Some M4A files also carry `primingoffset`, a base64 big-endian integer. Values seen: 2112 and 1088 samples. 2112 is the usual AAC encoder delay. Serato 5 wrote 2112 to both M4A test files although their containers declare 1024 and 1600 samples, so the value does not come from the container. See Timing for its effect.

### Serato's own library

Read only, to find the library and suggest music folders. DJSync never writes to it.

- **Confirmed.** Serato 5 keeps `master.sqlite` in `%LOCALAPPDATA%\Serato\Library` (schema version 203, WAL mode).
- **Confirmed.** `asset` has one row per track: `portable_id` is the path without the drive, `is_missing` marks files Serato lost, and `location_id` points to `connection`.
- **Confirmed.** A `connection.database_uri` that ends in `root.sqlite` stands for the system drive. `X:/_Serato_/Library/location.sqlite` stands for drive X; that form was seen as a connection, but without tracks.
- Some indexes need a collation that only Serato has, so queries use `NOT INDEXED`.
- **Confirmed.** The older `database V2` in `Music\_Serato_` is a list of blocks (four letters, big-endian length). Each `otrk` holds a `pfil`: the path without the drive, UTF-16 big-endian.

### Comments

DJSync only reads them. It never writes a comment to a music file.

- **Confirmed.** Serato shows the ID3 `COMM` frame without a label (its short description is empty), the M4A atom `©cmt`, and in FLAC the field `DESCRIPTION`, or `COMMENT` if there is no `DESCRIPTION`. Read this way, the comments of 855 files all matched `asset.comments` in Serato's library, 121 of them with a text.
- `COMM` frames with a label are notes of iTunes (`iTunNORM`, `iTunSMPB`) and of converters. Serato's library does not have them.
- WAV and AIFF use the same `COMM` frame in their ID3 chunk. None of the checked files had a comment there.

## rekordbox 6.8.5

### Opening the database

- **Confirmed.** SQLCipher 4 defaults with the published key.
- **Confirmed.** `options.json` holds the real path under `db-path`.
- The journal mode is WAL here. One source reports rollback-journal mode for rekordbox 7.2.20, so both must be handled.

### Cue rows

- **Confirmed.** Hot cue A is `Kind` 1, `OutMsec` is -1, and `InFrame` is `floor(ms * 0.15)` (96945 gives 14541).
- A new, uncolored hot cue has `Color` -1. `ColorTableIndex`, `ActiveLoop`, `Comment`, `BeatLoopSize` and `CueMicrosec` are NULL.
- `usn` and `rb_local_usn` are NULL on the cue row itself.
- **Confirmed.** `Kind` 4 is skipped: C is 3 and D is 5. E to H as 6 to 9 follows the published list but was not tested here.
- **Confirmed.** `InMpegFrame` and `InMpegAbs` are 0 for a cue added to CBR and VBR MP3s, and `InPointSeekInfo` is NULL. **Differs:** the published notes expect in-file offsets for VBR MP3.
- WAV, AIFF, M4A and MP3 cues have NULL `InPointSeekInfo`. Only FLAC cues carry seek info.
- The analysis files (`ANLZ0000.DAT` and `.EXT`) hold no cues: their cue lists stay empty. The database is the only place to write.

What each edit changes (track 08, one edit at a time):

| Edit | `djmdCue` |
| --- | --- |
| add | new row |
| move (clear the pad, set it again) | old row removed, new row with a new `ID` and `UUID` |
| color | `ColorTableIndex` NULL to 62, `updated_at`; `Color` stays -1 |
| name | `Comment`, `updated_at` |
| delete | row removed; `rb_local_deleted` is never set |

Every edit also rewrites the track's `contentCue.Cues`, and updates `rb_local_usn` and `updated_at` on both `contentCue` and `djmdContent`. `djmdContent.CueUpdated` goes from NULL to 1 on the first edit, then up by at least 1 per edit.

- **Published, not confirmed here.** The 16 colors rekordbox offers, by `ColorTableIndex`, from [fantuz/rekordbox-migration-helper issue 231](https://github.com/fantuz/rekordbox-migration-helper/issues/231): 1 `305aff`, 5 `50b4ff`, 9 `00e0ff`, 14 `1fa392`, 18 `10b176`, 22 `28e214`, 26 `a5e116`, 30 `b4be04`, 32 `c3af04`, 38 `e0641b`, 42 `e62828`, 45 `ff127b`, 49 `de44cf`, 56 `b432ff`, 60 `aa72ff`, 62 `6473ff`. NULL or 0 is the default, drawn green.

### FLAC cues need a file offset

**Differs.** The published notes mention in-file offsets only for VBR and ABR MP3s. FLAC cues have them too, in `InPointSeekInfo`:

`4272128,11900257,4096`

1. first sample of the FLAC frame containing the cue (frame 1043 of 4096 samples)
2. byte offset of that frame, counted from the first audio frame (the bytes there are `ff f8`, a frame header)
3. block size

`OutPointSeekInfo` is `0,0,0` when there is no loop. **Confirmed** on five cues in two files: the first number is the cue's sample rounded down to a block, and the byte offset points at a frame header carrying the matching frame number. Both files use fixed 4096-sample blocks; FLACs with variable blocks stay off.

### `contentCue`

- **Confirmed.** One row per track, all cues as a JSON array.
- **Differs.** When a track's last cue is removed, the row stays with `[]`. The published notes say to remove the row.
- `ID` equals the track's UUID (`ContentUUID`). `rb_cue_count` is NULL.
- The JSON leaves out fields that are NULL. Its timestamps look like `2026-12-16T07:05:54.428+00:00`; table columns use `2026-12-16 07:05:54.428 +00:00`.

### Proof by replay

DJSync's writer repeated each of the 22 recorded cue edits on a copy of the database taken just before it. Every `djmdCue` row and every `contentCue` JSON matched what rekordbox wrote, apart from random IDs and times. Differences: `localUpdateCount` was 1 to 3 lower after six edits because rekordbox skips numbers, and `CueUpdated` was 1 lower after two edits that rekordbox saved in two steps.

The JSON can be rebuilt byte for byte from the `djmdCue` rows in `rowid` order (226 of 226 stored lists). DJSync checks this before touching a track and skips the track if it does not hold.

FLAC positions were computed for 45 real files and checked against the frame headers.

### Counters

After one added cue, `djmdContent.rb_local_usn` was 4264 and `contentCue.rb_local_usn` was 4265, so the track row was numbered first. **Confirmed** by the edit test: the track row takes the next number, `contentCue` the one after, and `agentRegistry.localUpdateCount` ends at least as high as the last number used. Some edits skip a number. `usn` stays NULL on new rows, and cue rows never get an `rb_local_usn`.

### Comments

**Confirmed**, by typing one in rekordbox and comparing the library before and after. `djmdContent.Commnt` (spelled that way) goes from an empty text to the comment. `TrackInfoUpdated`, a number stored as text, goes up by 1. `localUpdateCount` goes up by 2 and `rb_local_usn` of the track gets that last number. `updated_at` is set. `CueUpdated`, `contentCue` and the music file stay as they were. DJSync writes the same five values.

## Timing

Two independent measurements on the click tracks: the cues placed by hand, and the beatgrid each program computed. The click is at exactly 10.000 s in the source audio.

| Track | Decoded, nothing trimmed | Serato cue | rekordbox cue | Serato beat | rekordbox beat |
| --- | --- | --- | --- | --- | --- |
| MP3 A, no header | 10025 | 10031 | 10024 | 10030 | 10024 |
| MP3 B, Lavc | 10025 | 10046 | 10050 | 10050 | 10050 |
| MP3 C, LAME bad CRC | 10025 | 10046 | 10050 | 10050 | 10050 |
| MP3 D, LAME good CRC | 10025 | 10047 | 10044 | 10050 | 10050 |
| MP3 D, VBR | 10025 | 10046 | 10050 | 10050 | 10050 |
| WAV | 10000 | 9996 | 10000 | 10000 | 10000 |
| AIFF | 10000 | 9998 | 10000 | 10000 | 10000 |
| FLAC | 10000 | 10006 | 10000 | 10000 | 10000 |
| M4A | 10023 | 9950 | 10022 | 9952 | 10022 |

Serato beats are extended from the first anchor in `Serato Tempo Map`; those anchors look rounded to 10 ms except on M4A. All rekordbox cues except MP3 D (CBR) sit exactly on its beatgrid, so they were probably snapped and are not independent of the beat column. Hand placement in Serato is good to about 6 ms.

- **MP3, all header types: no offset.** **Differs** from the published 26 ms rule, which compares Traktor with rekordbox. Serato and rekordbox both leave the encoder delay in, and both count the Info/Xing frame as 26 ms of audio. Type A differs by 6 ms, within the rounding and placement error.
- **WAV, AIFF, FLAC: no offset.**
- **M4A: 48 to 96 ms, for the kinds that were measured.** Cues written with this offset were checked on the clicks in both programs. rekordbox counts every sample. Serato leaves out the samples the edit list skips, and then 2112 more. Beatgrids of four generated AAC files at 44.1 kHz fit that:

  | Edit list skips | Serato `primingoffset` | Serato beat | rekordbox beat | Offset used |
  | --- | --- | --- | --- | --- |
  | no edit list | 1088 | 9975.3 | 10022 | 48 ms |
  | 0 | 1088 | 9975.3 | 10022 | 48 ms |
  | 1024 | 2112 | 9952.1 | 10022 | 71 ms (also checked by eye) |
  | 2112 | 2112 | 9932.1 | 10022 | 96 ms |

  Serato rounds the beat to 10 ms before it subtracts `primingoffset`, so each row is good to 5 ms. Not measured, and refused: ALAC, other sample rates, other edit lists, and files with an `iTunSMPB` tag. 16 of the 21 M4A files in the surveyed library are ALAC.
- **How that was found.** Serato's beat is exactly 2112 samples before the true position; rekordbox is late by the container's own priming (1024 samples here). Serato is therefore 71 ms earlier on this file. The one real M4A has different priming (1600), and its result is unclear because its cues were not on a known point.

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

## Checked in the programs

DJSync wrote cues to nine tracks and both programs showed them: positions, names, colors, a rename, a deletion, and rekordbox pads C and H (`Kind` 3 and 9). rekordbox left the rows as written. Serato 5 showed cues it had never seen in files that had no tags. It could not open an AIFF file named `.wav`.

Serato updates a file's modified time when it saves tags, so size and time are enough to notice a change.

## Still to measure

1. M4A offset for ALAC, for edit lists that skip 1600 or 2048 samples, and for files with `iTunSMPB`.
2. The RGB value of each `ColorTableIndex`, on this machine.
3. rekordbox pads E to G.
4. Whether Serato overwrites tags that changed while it was open.

After rekordbox was closed, no `rekordbox` process of any name was left running (checked once).
