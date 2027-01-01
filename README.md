# redumper — Low-Level Optical Disc Dumper

redumper is a cross-platform command-line tool for creating accurate optical disc dumps. It provides a low-level, byte-perfect workflow for CDs, including incremental refinement, SCSI/C2 error recovery, raw subchannel preservation, and automatic audio-offset detection. It also supports dumping of DVD, HD DVD, and Blu-ray media.

redumper was originally created for the [Redump](https://redump.info/) disc-preservation initiative and is now the default dumping software used for Redump optical-disc submissions.

redumper is written from scratch in C++ and runs on Windows, Linux, and macOS.

## Features

- Low-level CD acquisition with compatible PLEXTOR and MediaTek-based drives
- Sample-granular dump state for incremental refinement across multiple drives
- SCSI and C2 error detection, retries, and repair
- Automatic drive read-offset correction and disc write-offset detection
- Raw, uncorrected subchannel storage with TOC- and Q-based track splitting
- Lead-in, pre-gap, and lead-out extraction on supported drives
- Protection analysis, image information, hashing, and skeleton generation
- High-level DVD, HD DVD, and Blu-ray dumping
- Raw DVD and Blu-ray sector dumping with [OmniDrive](https://github.com/RibShark/OmniDrive) firmware
- Nintendo GameCube, Wii, and Wii U disc dumping with OmniDrive firmware
- Raw CD stream dumping, PlayStation wobble capture, and Dreamcast GD-ROM dumping with [SpiralDrive](https://archive.org/details/spiral-drive-firmware) firmware
- DVD CSS key extraction and title-key recovery
- Xbox and Xbox 360 DVD dumping with compatible Kreon or OmniDrive firmware
- Drive capability testing and selected firmware flashing tools

## Quick start

Download and extract the archive for your platform from the [latest GitHub release](https://github.com/superg/redumper/releases/latest). The release workflow publishes x86, x64, and ARM64 builds where supported.

Insert a disc and run redumper without arguments:

```console
redumper
```

This is equivalent to `redumper disc`, the aggregate workflow that dumps the disc and produces the applicable output files. Unless explicitly configured, redumper selects the first available drive containing a disc and generates an image name from the date and drive identity.

By default, redumper records errors but performs no sector retries. For a dump that retries SCSI/C2 errors, specify an appropriate retry count:

```console
redumper disc --retries=100
```

Existing output files are protected unless `--overwrite` is supplied.

For the complete command and option reference, run:

```console
redumper --help
```

## Platform notes

### Windows

Specify a drive by its drive letter:

```console
redumper --drive=E:
```

The trailing colon is optional.

### Linux

The disc must be unmounted before redumper accesses it. Specify the generic SCSI device, not the block device:

```console
redumper --drive=/dev/sg1
```

Use `/dev/sgN`, rather than `/dev/srN`, because redumper sends SCSI commands that change drive state, such as the requested read speed. If automatic drive detection does not work on a distribution whose sysfs layout differs from the kernel convention, pass the device path explicitly. Disabling removable-media automounting is recommended on dedicated dumping systems.

### macOS

Specify the drive by its BSD name, which can be found with `diskutil list`:

```console
redumper --drive=disk2
```

The macOS archive contains `bin/redumper` together with private C++ runtime libraries under `lib`. The executable resolves those libraries relative to its own location through `@executable_path/../lib`, so extract and move the complete directory tree rather than copying the executable by itself.

macOS 10.15 and later place Desktop, Documents, and Downloads behind its [privacy-controlled Files and Folders policy](https://support.apple.com/guide/security/controlling-app-access-to-files-in-macos-secddd1d86a6/web). That policy applies to command-line programs through the terminal application that launched them. redumper also requires a lower-level operation than normal file access: after unmounting the disc, it asks IOKit to create an MMC device user client, obtains a `SCSITaskDeviceInterface`, and requests exclusive access so it can send raw SCSI commands directly to the drive.

When redumper is launched from a privacy-controlled directory and macOS blocks creation of that IOKit user-client plug-in, `IOCreatePlugInInterfaceForService` returns `kIOReturnNoResources`. IOKit formats that generic status as `(iokit/common) resource shortage`; in this situation it does not indicate that the Mac is low on memory or disk space. redumper reports the failure as:

```text
error: failed to create service plugin interface, MACH ((iokit/common) resource shortage)
```

Move the entire extracted redumper directory to a normal local location outside Desktop, Documents, and Downloads—for example `~/Applications/redumper`—and run `bin/redumper` from there. This both preserves the executable-to-library layout and avoids the privacy boundary while redumper establishes its IOKit SCSI connection.

## Drive support

For accurate CD dumping, use a drive recognized by redumper. Compatible PLEXTOR drives use vendor-specific negative-range D8 CDDA access, which allows redumper to recover the complete disc lead-in; supported LG, ASUS, LITE-ON, and other MediaTek-based drives use the BE CDDA path and, where available, vendor-specific cache access.

The authoritative drive database is maintained in [`drive.ixx`](drive.ixx). The installed executable can display it directly:

```console
redumper --list-recommended-drives
redumper --list-all-drives
```

Generic MMC drives can be used experimentally, but firmware limitations may prevent a complete or byte-perfect CD dump. DVD, HD DVD, and Blu-ray dumping generally does not require a specific model. Xbox and Xbox 360 DVD media are the exception and require a compatible drive with Kreon or OmniDrive firmware.

Compatible drives running [OmniDrive](https://github.com/RibShark/OmniDrive) firmware can use redumper's raw DVD and Blu-ray acquisition paths. Enable them explicitly with `--dvd-raw` or `--bd-raw`:

```console
redumper disc --drive=<drive> --dvd-raw
redumper disc --drive=<drive> --bd-raw
```

OmniDrive also enables redumper to dump Xbox, Xbox 360, Nintendo GameCube, Wii, and Wii U discs. redumper detects these proprietary formats and automatically uses the appropriate raw acquisition path; Nintendo discs are also descrambled as part of the dump. No additional raw-mode option is required. If you are getting SCSI errors with OmniDrive, try lower the transfer length (`--dump-read-size`).

### Test an unknown drive

`drive::test` replaces the former manual generic-drive evaluation procedure. Insert a known-good mixed-mode CD containing at least one data track and one audio track, then run:

```console
redumper drive::test --drive=<drive>
```

The test probes supported READ CD variants and sector layouts, D8 support, PLEXTOR lead-in access, readable pre-gap and lead-out ranges, and the MediaTek F1 cache-read command. Add `--verbose` to include SCSI failures. If a drive hangs while a vendor-specific probe is attempted, power-cycle it and skip that probe on the next run:

```console
redumper drive::test --drive=<drive> --drive-test-skip-plextor-leadin
redumper drive::test --drive=<drive> --drive-test-skip-cache-read
```

To detect the read offset and the C2 shift of a drive, insert a disc and provide the dump files prefix of an error-free dump of the same disc. Only these two detections run in this mode:

```console
redumper drive::test --drive=<drive> --drive-test-reference=<path/name>
```

The read offset is the position at which a sector read from the disc is found in the reference `.scram` file. It is relative to the reference, so make the reference dump with a drive whose read offset is known.

Some drives report C2 error pointers shifted against the data they belong to. Detecting the C2 shift needs an error-free reference dump and a disc with the same data that reads with C2 errors. There are two ways to get such a pair:

- Two discs of the same mastering, one clean and one damaged. Dump the clean disc as the reference and insert the damaged disc for the test. A different mastering of the same title does not work, because its data does not match the reference.
- Any CD of no value. Dump it first as the reference, then damage it on purpose, for example by drawing on the data side with a black permanent marker or anything else that introduces C2 errors, and insert it for the test.

The disc is read once and compared with the reference `.scram` and `.state` files, and the shift at which the differing samples line up with the reported C2 errors is printed. The scan stops as soon as enough C2 errors are collected, and `--lba-start` and `--lba-end` limit it to the damaged area.

The normal `disc` workflow can also attempt to detect the sector order of an unrecognized generic drive:

```console
redumper disc --drive=<drive> --drive-type=GENERIC --auto-detect
```

## Common workflows

### Choose the output location

```console
redumper disc --drive=F: --retries=100 --image-name=my_dump --image-path=my_dump_directory
```

This dumps the disc in drive `F:`, retries erroneous sectors up to 100 times, and writes files using `my_dump` as the basename under `my_dump_directory`. Add `--verbose` for detailed diagnostics.

Options accept either `--option=value` or `--option value` syntax.

### Refine an existing dump

```console
redumper refine --drive=G: --speed=8 --retries=500 --image-name=my_dump --image-path=my_dump_directory
```

This re-reads unresolved areas of an existing dump, possibly with a different drive or speed. Keep the same image path and name so redumper can find the dump state created by the initial pass.

### Force a track split

```console
redumper split --force-split --image-name=my_dump --image-path=my_dump_directory
```

Normally, track splitting fails if required sectors contain errors or are inaccessible. `--force-split` generates the BIN/CUE output anyway for analysis or experimentation; it should not be treated as a verified dump.

## How CD dumping works

Compatible drives read every track as audio, including data tracks, using D8 or BE CDDA commands. The initial pass proceeds linearly from beginning to end and skips known slow regions such as multisession gaps. Avoiding backward seeks during this pass reduces unnecessary drive wear.

Supported PLEXTOR drives can read session lead-in through a negative LBA range. Many supported MediaTek-based drives read about 135 of the 150 pre-gap sectors and may recover otherwise locked lead-out sectors through a cache-read command. Some rare discs contain non-zero data earlier in the lead-in and therefore require a capable PLEXTOR drive.

The primary scrambled CD dump (`.scram`) reserves 45,150 sectors before LBA 0: ten minutes, the largest negative MSF range addressable for first-session lead-in access.

redumper corrects the drive read offset during acquisition. The combined offset remains uncorrected until splitting, when the disc write offset is derived. Dump state is recorded for every stereo sample—588 state values per CD sector—using states such as `SUCCESS`, `SUCCESS_SCSI_OFF`, `SUCCESS_C2_OFF`, `ERROR_C2`, and `ERROR_SKIP`. This allows later refinement at sample granularity with drives that have different read offsets.

Subchannel data is stored raw, multiplexed, and uncorrected. redumper can split from either the drive TOC or corrected Subchannel Q information without rewriting the stored subchannel data. This preserves protection-related data, including LibCrypt and SecuROM patterns, for later analysis and leaves room for future extraction of R-W content such as CD+G and CD+MIDI.

Write-offset detection combines several available signals, including the difference between data-sector MSF and Subchannel Q MSF, data/audio boundaries, silence-based Perfect Audio Offset detection, and CD-i Ready data in index 0. Unless forced, splitting stops when its required sector range contains SCSI/C2 errors or cannot be read.

## SpiralDrive

[SpiralDrive](https://github.com/superg/spiraldrive) is custom optical drive firmware developed alongside redumper, currently available for the PLEXTOR PX-W5224A. The PX-W5224A is the initial implementation, chosen because its firmware is simple, being CD only, and support for more drives will be added. SpiralDrive keeps every stock command working and adds operations that give redumper direct access to everything the drive reads from the disc spiral. Firmware images are linked from the SpiralDrive repository and are flashed with `redumper flash::plextor`, as described in [Firmware flashing](#firmware-flashing).

With a drive running SpiralDrive firmware, redumper can:

- capture the PlayStation wobble, which carries the SCEx string (`spiral::wobble`)
- capture the secondary spiral on supported TAGES CDs (`spiral::tages`)
- extract the data that differs between the two spirals (`spiral::tages::extract`)
- enable the Dreamcast GD-ROM HD session, so that the disc appears as a standard multisession disc (`spiral::dreamcast`, `--spiraldrive-dreamcast`)
- replace the TOC of a disc that the drive cannot recognize with a fixed one, so that the disc loads and can be dumped (`spiral::faketoc`)
- dump a CD or a Dreamcast GD-ROM at the lowest possible level, as one raw stream that runs from the lead-in to the lead-out (`spiral::dump`), and build a regular redumper dump from it (`spiral::refine`)

### TAGES secondary spiral

Some TAGES CDs store additional data on a secondary spiral. After `spiral::dump`, leave the disc in the drive and run `spiral::tages` with the same image name.

```
redumper spiral::tages --image-name=my_dump
```

If redumper finds a secondary spiral, it saves the dump as `my_dump.tages.main.raw`, `my_dump.tages.c2.raw` and `my_dump.tages.sub.raw`.

To save the data from the first differing sector through the last as `my_dump.tages.bin`, run

```
redumper spiral::tages::extract --image-name=my_dump
```

### Raw stream dumping

`spiral::dump` moves the pickup to the earliest readable point of the disc and captures everything the drive reads from there to the lead-out of the last session: lead-in, pre-gaps, program areas, the gaps between sessions, and lead-out. The drive never seeks, retries, or filters during the capture. The result is three capture files: main channel data (`.main.raw`), C2 error bits (`.c2.raw`), and raw subchannel (`.sub.raw`).

Because the pickup only follows the spiral, the dump does not depend on the TOC, on sector addresses, or on track and session boundaries. Everything recorded on a physically continuous spiral is dumped in the order it lies on the disc, including the areas that regular read commands cannot address, and damaged areas are stored as they read, marked by their C2 bits. Where a small break makes the drive lose the track, it locks again nearby and the capture goes on from there; `spiral::refine` later places each stretch by its Q addresses. The only limit is a significant physical discontinuity of the spiral, which leaves the pickup no track to follow.

For the same reason a ringed disc, or a disc with an advanced protection such as manipulated subchannel addressing, for example bleem! for Dreamcast, dumps without any slowdown: nothing in the capture waits for an address or retries a read. A bleem! disc can only be dumped with `spiral::dump`.

Always set `--speed` for `spiral::dump`, because without it redumper requests the highest speed of the drive. On the PX-W5224A use a speed of 16 or lower; anything higher is too fast for a raw capture. Depending on the condition of a Dreamcast disc, C2 and subchannel can lose sync with the main data in the HD area, which makes the disc impossible to dump. If that happens, reduce the speed to 4.

`spiral::dump` works on a Dreamcast GD-ROM as well: with `--spiraldrive-dreamcast` a single capture holds the SD area, the HD area, and everything between them.

By default the HD session of a GD-ROM is hidden. The lead-in of the first session, the SD area, holds no pointer to a following program area, so the disc looks like a single-session disc that ends at the SD lead-out, both to a drive and to a capture that follows the pointers. That is why the option is needed in the first place.

`--spiraldrive-dreamcast` has two meanings, depending on the command. With the `disc` command it enables the HD session in the drive before the dump starts, so that the regular commands can read it. With `spiral::dump` it changes nothing in the drive: it only tells the capture not to stop at the lead-out of the first session, the SD area, and to go on in search of the second one, the HD area.

### Building a dump from a capture

`spiral::refine` needs no drive. It reads the capture files, places every captured sector by its subchannel Q address, and writes the same dump files that the `dump` command produces, including the TOC. From there the dump is processed like any other, starting from the `split` command.

When the dump files already exist, `spiral::refine` merges the capture into them instead: a sample is taken from the capture only where the capture read it without errors and the dump did not. `spiral::refine` can be run any number of times, once for every new capture of the disc. Each run is the equivalent of the ordinary `refine` command with one retry, at the lowest level: the whole disc is read once more and only the samples that were still in error are replaced. Capture the disc again, at a different speed or on a different drive, and repeat until no errors remain.

By default `spiral::refine` reads the capture stored under the image name. Use `--spiraldrive-capture` to give the file prefix of another capture.

`spiral::refine` reconstructs positions in one of two modes. By default every stretch of the capture goes where its Q addresses put it. With `--spiraldrive-positional`, a stretch whose addresses fall out of sequence is instead placed by frame count, directly after the previous stretch, and placement returns to the Q addresses once they agree with the count again. This mode is for discs that repeat address ranges along the spiral. It is always used for a bleem! disc, which is detected automatically.

None of this means that redumper can split an arbitrary ringed disc. The dump holds everything the drive read, but the split still needs the ring edges described in some way. `--force-split` produces tracks, but a correct split that lets separate dumps of a ringed disc be verified against each other takes more: further work on the split, or an analysis of the ring edges that is provided to redumper. Treat this as advanced use.

### Examples

#### Get the PlayStation wobble

```console
redumper spiral::wobble --drive=<drive> --image-name=my_dump
```

This captures subchannel Q (`.subq.raw`) and the wobble signal (`.wbl.raw`) of the disc and decodes the wobble into `.wobble`. On the PX-W5224A the firmware always captures the wobble at 4x, whatever speed is requested.

The wobble carries a serial stream of 250 bits per second at 1x, so one bit lasts 0.3 sectors. A character takes 11 bits (one start bit, eight data bits, two stop bits), which is 3.3 sectors. The four characters of an SCEx string therefore stretch over 13.2 sectors, and the string repeats about every 18.6 sectors, four times per second at 1x.

`.wobble` holds one byte per character time, 10 bytes per 33 sectors, counted from LBA -45150, the same origin as `.scram`. A byte holds the character that starts in its character time, or zero when no character starts there, so an SCEx string shows as four character bytes followed by one or two zero bytes. Byte `N` starts at LBA `-45150 + N * 3.3`, and an LBA falls into byte `(LBA + 45150) * 10 / 33`. The lead-in ends at byte 13636 (LBA -150) and the program area starts at byte 13681 (LBA 0), so the offsets of the first and the last character in the file give the range of the disc that carries the wobble.

#### Enable the Dreamcast HD session

```console
redumper spiral::dreamcast --drive=<drive>
```

The drive then reports the HD area of the GD-ROM as session 2 and reads it with regular commands. This command works on its own, so the disc can then be dumped with any other dumping tool. Ejecting the disc resets the drive to the stock single-session view. To do that without ejecting, run:

```console
redumper spiral::dreamcast --drive=<drive> --spiraldrive-dreamcast-disable
```

#### Load a disc that the drive does not recognize

```console
redumper spiral::faketoc --drive=<drive>
```

Some discs have a lead-in or a protection that keeps the drive from finishing disc recognition, so the disc never becomes ready. With the fake TOC enabled the drive skips reading the TOC from the lead-in and reports a fixed one instead: a single audio track that runs from 00:02:00 to a lead-out at 255:59:74, far past the end of any disc. The command needs no ready disc, and `--drive` has to be given, because a drive without a recognized disc is not selected automatically.

The fake TOC applies from the next disc recognition, so reinsert the disc after enabling it. It stays enabled across tray cycles until the drive is reset or it is disabled:

```console
redumper spiral::faketoc --drive=<drive> --spiraldrive-faketoc-disable
```

The flow is: enable, reinsert the disc, dump, disable. While the fake TOC is enabled, `spiral::dreamcast` is rejected by the drive.

#### Dump a Dreamcast disc

```console
redumper disc --drive=<drive> --spiraldrive-dreamcast --retries=100 --image-name=my_dump
```

`--spiraldrive-dreamcast` enables the HD session first, and the regular redumper workflow then dumps both sessions, the SD and the HD area, in one go and splits them into tracks.

#### Dump any CD or GD-ROM at the lowest level

```console
redumper spiral::dump --drive=<drive> --speed=8 --image-name=my_dump
redumper spiral::refine --image-name=my_dump
redumper disc --continue=split --image-name=my_dump
```

The first command captures the raw stream, the second builds the dump files from it, and the third continues the regular workflow from the track split, which needs no drive.

A Dreamcast GD-ROM is dumped the same way, with `--spiraldrive-dreamcast` added to the first command only:

```console
redumper spiral::dump --drive=<drive> --speed=8 --spiraldrive-dreamcast --image-name=my_dump
```

A bleem! disc can only be dumped this way, and it needs no extra option.

If the split reports errors, capture the disc again under another name, merge that capture into the dump, and repeat the split:

```console
redumper spiral::dump --drive=<drive> --speed=4 --image-name=my_dump_2
redumper spiral::refine --image-name=my_dump --spiraldrive-capture=my_dump_2
redumper disc --continue=split --overwrite --image-name=my_dump
```

## Firmware flashing

redumper contains flashing commands for selected MT1339, MT1959, Samsung SD-616F/T, and PLEXTOR drives:

```console
redumper flash::mt1339 --drive=<drive> --firmware=<firmware.bin>
redumper flash::mt1959 --drive=<drive> --firmware=<firmware.bin>
redumper flash::sd616 --drive=<drive> --firmware=<firmware.bin>
redumper flash::plextor --drive=<drive> --firmware=<firmware.bin>
```

> [!WARNING]
> Firmware flashing is inherently dangerous and can permanently brick a drive. Use only firmware intended for the exact drive and chipset, keep the drive connected throughout the operation, and ensure power cannot be interrupted. `--force-flash` bypasses vendor/model verification and increases the risk; use it only when you fully understand the target hardware.

## Building from source

redumper uses C++20 modules. The CI-supported build environments use:

- CMake 3.28 or newer
- LLVM/Clang 18 and Ninja on Linux and macOS
- Microsoft Visual Studio 2022 on Windows

The checked-in toolchain files under [`cmake/toolchains`](cmake/toolchains) define the supported platform and architecture combinations. For example, an x64 Linux release build is configured and tested with:

```console
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-x64.cmake
cmake --build build
ctest --test-dir build --output-on-failure
```

On x64 Windows with Visual Studio 2022:

```console
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/windows-x64.cmake
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

If a suitable GoogleTest installation is not available, the test configuration downloads it during configuration and requires network access at that stage. The complete release matrix is in [`.github/workflows/cmake.yml`](.github/workflows/cmake.yml).

## Author

redumper is created and maintained by [Hennadiy Brych](https://github.com/superg). Discord: **supermegag**.

## Need help?

Start with `redumper --help` and, for drive questions, include the output of `redumper --list-all-drives` or `redumper drive::test --verbose` as applicable. For bugs and project questions, open an issue in the [redumper issue tracker](https://github.com/superg/redumper/issues) and include the exact command plus the complete error or warning output. Do not upload or attach copyrighted disc contents.

## License

redumper is free software licensed under the [GNU General Public License, version 3](LICENSE).
