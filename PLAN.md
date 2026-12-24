# DJSync plan

DJSync keeps hot cues in sync between Serato DJ Pro and rekordbox, in both directions, on Windows.
Everything runs locally. The only network code is `update`, which asks the project's GitHub releases for a newer version and downloads it when the user says so.

Work stops at the end of every phase for review.

## Ground rules

- Real libraries are read-only until the end of Phase 1. Until then every write goes to a copy under `local/`, which git ignores.
- A format claim counts as true only after it matches real files. Results live in `docs/FORMATS.md`, marked **confirmed**, **differs** or **open**.
- An open item turns its feature off. It is never guessed.

## Architecture

```
src/core/       no UI, no Win32 windows; everything here is testable from the command line
  bytes         bounds-checked big/little endian reads
  serato        Markers2 and Markers_ decode/encode; unknown entries kept as raw bytes
  tagfile       finds the Serato tags, title, artist and length in MP3, AIFF, WAV, FLAC, M4A
  mpeg          first MPEG frame, Xing/Info, LAME tag and its CRC
  rekordbox     opens master.db, reads and writes cues
  tagwrite      byte-exact tag changes, verified before and after the swap
  library       LibraryProvider interface: SeratoProvider, RekordboxProvider
  sync          three-way comparison; pure function from three states to a list of changes
  engine        runs a sync; owns DJSync's own database: agreed cues, conflicts, history
  journal       snapshots, restore, crash recovery
  watch         tells when music or the rekordbox library changed
  update        finds, downloads, checks and swaps in a new version
  locate        finds both libraries and suggests music folders for the setup; only reads, on private copies
src/cli/        djsync-cli: dumps, comparisons, database diff
src/app/        screens, and the worker thread that owns the engine
src/ui/         window, D3D11, tray, theme, text, animation, widgets
tests/          doctest; synthetic fixtures only
third_party/    pinned, vendored source
```

### Decisions

| Topic | Decision | Why |
| --- | --- | --- |
| Writing tags | Our own reader and writer. The writer replaces only the Serato tag bytes. | Tag libraries re-render the whole tag when they save, which can change frames we promised not to touch. |
| Unknown marker entries | Kept as raw bytes, in order | Flips and future entry types survive. |
| File replacement | Write a temp file beside the original, flush, verify, then `ReplaceFileW` | A crash leaves either the old file or the new one, never half of one. |
| Database replacement | Edit a copy in one transaction, integrity check, confirm rekordbox is closed and the original is unchanged, swap | Same reason. |
| Database key | rekordbox uses one published key for every install. It is needed in the source, as in other open source tools. | There is no per-user secret to protect. |
| Rekordbox layouts | A list of recognised schemas. Anything else is read-only. | Refuse rather than guess. |
| Sync logic | Pure function, no I/O | Every conflict and deletion case can be tested exhaustively. |
| Threads | One worker owns all file and database work. The UI reads immutable snapshots. | The UI thread can never block on disk. |
| Updates | The address `releases/latest` redirects to the newest version. The exe must match its SHA-256 and carry DJSync's name and exactly that version. It is put beside the old one and swapped with `ReplaceFileW`. | One request without an account or limit. The running exe can be replaced, and the old one is kept until the new one has started. |
| UI rendering | Win32, D3D11 flip model, FreeType, custom-drawn widgets | One small exe with full control over how it looks. |

### Interface

- A normal resizable window with a custom title bar, so snap and the Windows 11 snap menu keep working.
- Springs keep their velocity when retargeted, stepped so that 60, 144 and 240 Hz give the same result.
- Fonts and icons are embedded, because DJSync ships as one exe.
- Letters stand at their exact position with kerning, not on whole pixels, and follow the ClearType setting of Windows (`src/ui/fonts.cpp`, `src/ui/glass.cpp`).
- Ease-out for things entering or leaving, ease-in-out for things moving on screen, never ease-in. Most motion stays under 300 ms. Nothing animates on keyboard-triggered actions. Reduced motion keeps fades and drops movement.

## Dependencies

| Library | Version | Added in |
| --- | --- | --- |
| SQLite3 Multiple Ciphers | 2.8.0 (SQLite 3.54.1) | Phase 0 |
| doctest | 2.5.3 | Phase 0 |
| Dear ImGui | 1.93.1 | Phase 3 |
| FreeType | 2.15.0, only the TrueType and CFF parts | Phase 3 |
| Inter, Sora, Lucide (fonts and icons) | 4.1, Google Fonts, 1.96.0 | Phase 3 |

Toolset: Visual Studio 2026, MSVC 14.52, static runtime, x64.

## Phases

### Phase 0: prove the formats
Command line only, on copies.
1. Read every Serato tag in the test files; check that decode then encode gives the same bytes.
2. Read rekordbox cues; record the real schema.
3. Compare both sides per track and measure timing by MP3 header type.
4. Diff `master.db` before and after adding, moving, recoloring and deleting one cue.

**Done when** `docs/FORMATS.md` answers each claim with evidence.

### Phase 1: read and write
Providers, tag writer, database writer, snapshots, restore, audio payload hash check. Ends with a manual test in both programs.

### Phase 2: sync engine
Three-way comparison, conflicts, deletion guard, queue for a running rekordbox, crash recovery, including a test that kills the process mid-write.

How it behaves:

- Each side's own numbers are stored per pad after both programs were read back, so rounding is never seen as an edit.
- There is no stored queue. Changes for rekordbox are worked out again on every sync until they are written, so nothing can go stale.
- Missing Serato tags, or a track that was removed from rekordbox and added again, never count as deleted cues.
- If Serato is open and saves old cues over a sync, the cues are written once more. If they disappear again, that is taken as the user's choice.
- After a restore, a deletion that was undone is not repeated.
- Loops, and copying memory cues to free Serato pads, come in Phase 5: both need the same stored links.

Measured on 5,000 small synthetic tracks: 0.6 s when nothing changed, 29 s for a first sync that writes 20,000 cues to rekordbox.

### Phase 3: UI and animation
Theme and animation system, then one finished screen (Library detail), then the rest.

Done. Setup, Libraries, Library detail, Conflicts, History and Settings run on the real engine. Each track has two strips on one time line, Serato above rekordbox, so a difference is visible as a gap or a step. During a sync the missing cues travel from one strip to the other as they are written.

- One worker thread owns the engine. The window thread gets finished results and never waits for a file.
- If rekordbox is open, its cues wait and are added when its process ends. The app sleeps on the process handle.
- `src/app/format.cpp` turns the exact cause of a skipped track into what happened and what to do next.
- `djsync-shots <folder>` draws every screen and state offscreen at 100, 150 and 200% and records a film. `djsync-shots --check` measures that every icon is centered.
- `DJSync --frame-log <file>` writes frame times and missed refreshes. Measured on Windows 10 (19045) at 120 Hz with 5,000 made-up tracks: about 24 s of syncing and 2,940 frames per run, with 0 and 4 missed refreshes in two runs. The longest frame took 5.7 ms of the 8.3 ms available.

### Phase 4: tray
Flyout, menu, start with Windows, auto-sync.

Done. DJSync keeps running next to the clock when its window is closed.

- The window and the small window of the tray icon share one graphics device. It is released five seconds after the last use and made again when the mouse reaches the icon, so the flyout opens at once. Idle in the tray: no processor time, 23 MB.
- Automatic sync never polls. `watch` reports a change once a folder has been quiet for four seconds, a check then looks for cues to write, and only that starts a sync. What could not be written is not tried again until something changes.
- A sync from the tray never opens a question. A large deletion is held back and shown in the flyout with a button that opens it.
- A second start brings up the first window. If the first one is just ending, the second takes over.
- A database that another program holds for a moment is tried again for three seconds.
- A backup is created in one step. One that was never finished held nothing and is cleared away at the next start.
- For tests: `--data`, `--rekordbox`, `--startup-root` and `--rekordbox-process` keep a run away from the real library and the real startup list.

### Phase 5: loops and release
Loops, final visual pass, clean Windows 10 and 11 runs, README, Actions workflow.

Done:

- First start in three steps: your libraries, music folder, review. `locate` finds the libraries and suggests the folders that hold most of the tracks both programs know. A library can also be chosen by hand, there and in Settings. The libraries are looked for again when the window gets the focus, so installing or opening rekordbox in between is enough.
- Serato's own library is only used for these suggestions. Its cues are in the music files.
- Updates: DJSync looks at the start and once a day, on a thread of its own, and never complains when there is no connection. A new version shows a small notice; nothing is downloaded before the user chooses Update. A running sync ends first. The old program waits up to ten seconds for the new one and puts itself back if that one ends with an error.
- `tools/release.ps1` publishes a version. The text under its number in `CHANGELOG.md` becomes the release page.
- License texts are inside the exe (Settings, Show licenses), because the exe is distributed alone.
- `.github/workflows/build.yml` builds with the pinned toolset, runs every test, starts the app once, and attaches the exe and its SHA-256 to a release when a tag `v<version>` is pushed.
- Tests for a music folder that disappears during a sync, a disk that fills up during the backup, an empty folder and a missing rekordbox library.
- For tests: `DJSync --update-from <address>` (plain http only on this PC), `DJSync --serato <library>` and `djsync-cli find [<Serato library> [<rekordbox library>]]`.

Open:

- Loops and memory cues stay off. No real rekordbox library with either was available, so how it stores them is not confirmed.
- A run on Windows 11.
- An update from a real GitHub release. Until there is one, it is tested against a small server on the same PC.
- The exe is not signed. The SHA-256 comes from the same release as the exe, so it finds damage, not a stolen GitHub account.

## Download page

`index.html` and `site/`, shown by GitHub Pages from the root of `main`. One hand-written file with the app's colors, fonts and corners, and no framework. The pictures come from `djsync-shots` at the exact size they are shown at, so they stay sharp. The three newest pushes are written into the page and refreshed from GitHub when it answers. The version next to the button comes from the newest published release, because a new one takes minutes to build.

## Known risks

| Risk | Handling |
| --- | --- |
| The published 26 ms rule is documented for Traktor and rekordbox, not Serato, and gives no direction | Measure on real tracks before applying any correction |
| rekordbox may store in-file offsets for all MP3s and for FLAC, not only VBR MP3s | Check real rows; writing to a type stays off until its offsets are proven |
| rekordbox 6 collections may have no `contentCue` table | Detect by schema and handle each layout separately |
| Cloud Library Sync could conflict with a swapped database | Refuse to write if `cloudAgentRegistry` has rows. It is empty with cloud sync off; not tested with it on |
| Serato may save its own tags over ours when a track is loaded | Covered by a simulated test; not yet seen with Serato itself |
