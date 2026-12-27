![](site/card.png)
# DJSync: sync hot cues between Serato and rekordbox

DJSync is a free Windows app that copies hot cues from Serato DJ Pro to rekordbox and from rekordbox to Serato. Set a cue in one program and it shows up in the other, with its position, name and color.

**[Download DJSync for Windows](https://frankymade.github.io/DJSync/)**

![Cues set in Serato land in rekordbox, one goes the other way, and then a whole folder syncs in one click.](docs/images/demo.webp)

![A music folder in DJSync. Each track shows its Serato cues above its rekordbox cues.](docs/images/library.png)

- One exe. No installer and no admin rights.
- Your music and cues stay on your PC. There is no account. DJSync goes online only to ask GitHub for a newer version and to [count how many copies are in use](#how-copies-are-counted). You can turn both off.
- It shows every change before the first sync, and it makes a backup before each one.

DJSync is not affiliated with Serato or AlphaTheta.

## Install

1. Download `DJSync.exe` from the [download page](https://frankymade.github.io/DJSync/) or from [Releases](https://github.com/frankymade/DJSync/releases). You can also [build it](#build) yourself.
2. Put it in any folder and open it. It is not signed, so Windows may show "Windows protected your PC". Choose **More info**, then **Run anyway**.
3. To check the download first, compare it with the `.sha256` file next to it:

   ```powershell
   Get-FileHash DJSync.exe
   ```

To remove DJSync, turn off **Start with Windows** in Settings, delete the exe and its shortcut on the desktop, and delete `%LOCALAPPDATA%\DJSync`. That folder also holds your backups.

## First start

DJSync finds both libraries and suggests your music folder. If it finds nothing, you can choose the files yourself.

| 1. Your libraries | 2. Music folder | 3. Review |
| --- | --- | --- |
| ![Both libraries found](docs/images/setup-libraries.png) | ![Suggested music folders](docs/images/setup-folder.png) | ![What will change](docs/images/setup-review.png) |

After that:

- **Sync** writes the missing cues to each side. Close rekordbox first. If it is open, its cues wait and are written when you close it.
- **Automatic sync** (in Settings) does this a few seconds after you change a cue.
- Close the window and DJSync stays next to the clock.
- If Serato is open, load a track again to see its new cues.
- Comments you typed in Serato go to rekordbox with the cues.

![The small window next to the clock](docs/images/tray.png)

## Updates

When there is a new version, DJSync shows it when you open it. **Update** downloads it, checks it, and restarts DJSync in a few seconds. **Later** puts it away, and a small **Update available** button stays at the top of the window.

![A small notice about a new version, with the buttons What's new, Later and Update](docs/images/update.png)

- Your libraries, settings and backups stay as they are.
- A running sync is finished first.
- If the new version does not start, DJSync goes back to the one you had.
- To turn this off, use **Look for updates** in Settings.

## How copies are counted

I want to know if anyone uses DJSync, so it adds one to a download counter on GitHub. It does that by fetching a tiny text file from its own release: once when a copy is new, once on each day it runs, and once in 30 days.

- Nothing about you, your PC or your music is sent. GitHub sees your internet address, as with any download. I only see the totals.
- The totals are public: https://frankymade.github.io/DJSync/numbers.html
- To turn this off, use **Count this copy** in Settings.

## When both programs changed the same cue

Your main program wins. You can switch any single cue to the other one in **Conflicts**.

![The Conflicts screen](docs/images/conflicts.png)

## Restore a backup

Before every sync, DJSync saves the Serato tags of each file it will change and a full copy of the rekordbox library. It keeps the last 20.

1. Close rekordbox.
2. Open **History**.
3. Choose **Restore** next to the sync you want to undo.

Restoring is itself listed in History, so you can undo that too.

![The History screen](docs/images/history.png)

## What is supported

| | Read and written |
| --- | --- |
| Programs | Checked with Serato DJ Pro 5.0.0 and rekordbox 6.8.5. **Not tested with rekordbox 7 yet** |
| Cues | Hot cues on pads A to H: position, name and color |
| Comments | From Serato to rekordbox |
| Files | MP3, WAV, AIFF, FLAC, and M4A with AAC at 44.1 kHz |
| Windows | Made for Windows 10 (1809 or later) and Windows 11, 64-bit. Tested on Windows 10 22H2 |

If DJSync meets a rekordbox library or a file it does not know, it leaves it alone and tells you why.

## Known limits

- Loops and memory cues are not synced. They are left as they are.
- Comments go one way, from Serato to rekordbox. DJSync fills an empty comment and updates one that came from Serato. A comment you typed or cleared in rekordbox stays that way.
- Skipped, because their cue timing could not be measured: Apple Lossless (ALAC), M4A at other sample rates, and some M4A files from iTunes.
- FLAC files with changing block sizes, and files whose name does not match their content (an AIFF named `.wav`), are skipped.
- Tracks have to be in your rekordbox collection. For the ones that are not, DJSync can export an XML file to import in rekordbox.
- rekordbox has 16 cue colors. A Serato color becomes the closest one.
- Libraries that use rekordbox Cloud Library Sync are not written.

## Something not working?

[Report a problem](https://github.com/frankymade/DJSync/issues/new?template=problem.yml). It is a short form. Say which rekordbox version you have, and the file type if it is about certain tracks.

If you try DJSync with rekordbox 7, make your own copy of the library first, and please say how it went, also if everything worked.

## Build

You need Visual Studio 2026 with the C++ desktop workload, MSVC 14.52 and CMake 4.2 or later. Everything else is in this repository.

```powershell
cmake --preset x64
cmake --build --preset release
ctest --preset release -j 8
```

The result is `out/x64/Release/DJSync.exe`. The tests use made-up files only.

To publish a version, describe it in [CHANGELOG.md](CHANGELOG.md), commit, and run:

```powershell
powershell -ExecutionPolicy Bypass -File tools\release.ps1 0.2.0
```

It sets the version (also on the download page), tags it and pushes. GitHub builds it, runs the tests and publishes the exe, and DJSync offers it to everyone who has an older one.

The download page is [index.html](index.html). GitHub Pages shows it from the `main` branch, so a push to `main` updates it. [tools/make_site.py](tools/make_site.py) makes its pictures.

How the formats work and what was measured is in [docs/FORMATS.md](docs/FORMATS.md).

## License

DJSync is under the [MIT license](LICENSE). The software and fonts inside it are listed in [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES).

Serato is a trademark of Serato Limited. rekordbox is a trademark of AlphaTheta Corporation.
