# Agent guidance

This file holds durable working preferences and project rules for this repository.

The separate Ponytail section below preserves the complete [upstream AGENTS.md](https://github.com/DietrichGebert/ponytail/blob/main/AGENTS.md). Our repository-specific rules take precedence wherever they apply.

## Code style

- In new or modified C++ code, do not use empty brace initialization (`{}`). Prefer explicit assignments, `fill`, or parenthesized initialization where appropriate. Keep initialization obvious and complete before any value is read.
- Name new or renamed functions in `snake_case`, for example `read_sector`.
- Name variables in lowercase `snake_case`, including globals, locals, parameters and structure fields.
- Name constants, macros, and enum values in uppercase `SNAKE_CASE`, including `constexpr` constants.
- Do not add type suffixes to numeric literals unless required for correctness or compilation.
- Use `std::span` for non-owning views into read buffers.
- Use `int32_t` for LBA values and arithmetic.
- Use explicit loop termination conditions when known; do not use an infinite loop with `break` for normal successful completion.
- Do not define lambdas as local helpers inside a function body; write a regular function and call it. Use a lambda only where a callback is passed in place.
- Name new or renamed structure, enum, and other types in `PascalCase`, for example `DriveState` and `ReadMode`.
- Keep abbreviations and acronyms fully uppercase in PascalCase identifiers, for example `SpiralDriveCDB` instead of `SpiralDriveCdb`.
- Always write files with LF line endings, never CR/LF.
- Use the repository's `.clang-format` as the source of truth for C/C++ formatting. Read it before editing and run `clang-format` on changed code where available.
- Never disable `clang-format` with source directives unless the user explicitly requests it.
- Leave three empty lines after the include block. In files that use modules, leave one empty line between the includes and the module declaration, and three after the last module declaration or import.
- Leave two empty lines between function implementations, including before any comments attached to the next function. This spacing does not apply to function declarations.
- Start comments with lowercase text, use one sentence whenever possible, and omit the final period; preserve the casing of names, identifiers, and acronyms.
- Do not use semicolons in comments or in documentation. Split the sentence or use a comma instead.
- In CMake files, follow the same column limit where practical and use the available width instead of wrapping arguments onto many short lines.
- In CMake files, enclose string literals in double quotes, for example `"string"`.

## Message wording

- Do not hardcode command-line option spellings in error messages or help descriptions. Keep option names in their declarations and help listings.
- Help descriptions state what an option does. Error messages state what went wrong, without usage hints or suggested actions.

## Memory upkeep

- When the user states a clear, reusable working preference or a stable project rule, record it in this file during the task so future conversations can use it.
- Ask for clarification before recording an ambiguous rule. Do not record guesses, temporary task status, or unverified project facts.
- Keep this file concise. Replace outdated or conflicting entries instead of appending a running history.
- Keep the Ponytail section verbatim and separate; always refresh it from upstream main without pinning commit hashes, and record our overrides in the repository-specific sections above it.

## Repository ownership

- Never edit `.gitignore` or add ignore exceptions. The user manages that file and decides when exceptions are needed.

## Project rules

- Every thrown exception is terminal and is handled only by the root try/catch in `main()`, which prints the error and exits. Never add try/catch below `main()`, since catching there implies recovery; implement recovery through return values or status checks, not exceptions.

- Only the dump pass creates disc structure files such as `.physical` and `.dds`; refine never creates them.
- Filesystem size detection works in memory on the sectors as they pass in ascending order, from the disc in the dump pass and from the image while refine analyzes it, and never seeks back into the dump file.
- `drive::test` with its reference option runs only the read offset and C2 shift detection and skips the standard probes. The option holds the prefix of a good dump, reusable across drives, while a disc of the same title is in the drive, with C2 errors for the C2 shift. The detected read offset aligns the disc to the reference for the C2 shift. Both values are in the units of `drive.ixx` and are only printed.
- `cd/cd_ecc.ixx` holds everything ECC related for CD sectors: generation, verification and correction share one codeword core. Sector EDC goes through the helpers in `cd/cd_edc.ixx`. Do not calculate either inline elsewhere.
- `repair` and `repair::reset` change `.scram` and `.state` in place and work on runs of data sectors found by the sync search shared with split, which also gathers the modes of error free headers and mode 2 form 2 EDC statistics in the same pass. A sector cut off by the end of the file is not part of a run.
- `repair` processes only sectors with an erroneous state sample. It corrects mode 1 and mode 2 form 1 sectors by ECC with the erroneous samples as erasures, and a sector is written whole with every sample set to success only when ECC and EDC confirm it.
- A sector inside a run that `repair` cannot correct still gets its erroneous sync samples and its erroneous header sample (address by position, mode when the headers around agree) written and set to success. Erroneous sectors next to a run are attempted as its continuation, and nothing of them is written or counted unless confirmed.
- `repair` decides mode 2 form before correction, form 2 by either subheader copy, where an erroneous copy has no say next to an error free one, and takes an all-zero mode 2 result only when the mode and the subheader are known from error free data, because zero EDC and parity confirm nothing.
- `repair::reset` sets every state sample of an error free data sector to skip when its ECC or EDC does not match, and never changes `.scram`. Non-compliant mode 2 form 1 ECC matches. A zeroed mode 2 form 2 EDC matches only when zeroed form 2 sectors outnumber filled ones on the disc.
- Ring protection signatures live only in `detect_ring` in `cd/protection.ixx`, which turns a filesystem into LBA ranges. `rings` locates those ranges on the drive before a dump, and `protection` locates them in the image, always and by the signature alone, without looking at the state. Both store them through `ring_protect`, and `ctx.protection` is all a detected ring leaves behind. Offset shift correction stays with its option.
- A ring is the glue between two disc parts, an inner part copied from a retail game and an outer part with custom code. Align a ring range to filesystem boundaries such as a file start or a file end, and extend it to them when no meaningful file content is lost.
- SwapMagic, always written as one word, is a Datel filesystem with the volume identifier `ACTIONREPLAY`, or `AR2` on version 2.0, and the original files listed but zeroed, which is its signature. Its first ring is inside `/BIG.DAT` and every other ring lies in generated filler after the volume end with nothing to mark it, so the ring takes `/BIG.DAT` and everything from the volume end to the end of the track, and the track is trimmed to the ISO9660 size.
- HD Advance is a Datel `ACTIONREPLAY` filesystem as well, with every file and directory of the original zeroed and a volume that runs past the lead-out. `/SYSTEM.CNF` and the executable after it are the only content, and the executable keeps the size of the original with a zeroed end, which is the signature. The ring ranges go per file: `/BIG.DAT` up to `/SYSTEM.CNF`, the whole of `/PADDING`, and `/keyboard.mpg` to the end of `/talknet.mpg` as one range, because a ring lies across the boundary of the last two movies. The zeroed directories, `/BIG2.DAT` and `/codejunk.mpg` hold no ring and are read. Its ranges and those of SwapMagic stay separate, the two protections differ too much for a common base.
- The IMAPI dummy ring, named after the Windows IMAPI formatter of the only known disc, is a 16 MiB file of noise in the root directory, named by eight hex digits with the extension `.FIL`, which is the signature. No program on the disc opens it, the rings inside only break a copy of the whole disc. The ring takes the whole file, and the files and directories after it are read.
- A ring signature reads only sectors outside the ring ranges, because an image dumped with rings detection holds nothing inside them and can end right after the last sector that is read.
- A SpiralDrive capture can land past the end of a ring and miss readable sectors after it, so the gap of a capture is an upper bound of a ring and never its extent.
- A ring range end that cannot be located is marked open in `Ring` and takes its nominal position on the drive and the track write offset in the image.
- `rings` and `protection` look for a ring in every data track of every session.
- A filler track is a data track without a filesystem in a session before the filesystem that names the ring, marked by `tracks_before` in `Ring`. Its range keeps the first sector of the track, which gives the track mode and the position of the range on any drive, and takes one offset for both ends.
- CodeBreaker for Dreamcast is a two-session disc built on a DC-X image. Session 1 is one data track of random filler without a filesystem. Session 2 holds the boot header, `/DUMMY.BIM` with the start of the same filler, and the boot file `/PELICAN.BIN`. Every ring is in the filler with nothing to mark it, so the ring takes `/DUMMY.BIM` and the session 1 track, and the volume `CDROM` with both files is the signature.
- DC-X for Dreamcast has the CodeBreaker layout with its own filesystem trick. The volume descriptor points the little-endian root directory and L-type path table at garbage and keeps the big-endian ones, and the boot file after the filler is found only by the big-endian fields of its directory record. The ring takes the filler file `/DC-X\xFF.EXE`, whose name with the 0xFF byte is the signature, and the session 1 track.
- `iso9660::area_map` takes the M-type path table when the L-type one does not start with the root directory record.
- Every boundary of a ring range must be traceable in what `rings` prints. A ring that goes by a second volume names its base in `Ring`, and `rings` prints the maps of that volume as well.
- On DVD a ring range is exact LBAs with nothing to locate. `rings` and `protection` store it through `ring_protect_lba`, and the DVD dump does not read the sectors of a range and stores them as zeros with a good state. Do not find DVD rings by probing the drive, because a ring can be narrower than any practical probe step.
- `udf::area_map` in `filesystem/udf/udf_map.ixx` maps the UDF structures of a volume. Its base is added to every structure address and never to file data extents. The map ends with the sectors right after the structures that still carry a valid descriptor tag, listed as unreferenced, and `udf::metadata_end` is the end of the last structure in the map.
- A SwapMagic DVD is the filesystem of a retail game with the system identifier `PLAYSTATION` and the files zeroed, which together with a zeroed `/ROM_00.BIN` and a second volume whose descriptor is at LBA 0x30000 is its signature. The second volume keeps UDF structure addresses relative to its base and lists the boot files by absolute LBA. The ring takes the main metadata end to the second volume base, the second volume metadata end to the first file extent, and the whole of `/ROM_00.BIN`.
- The old Datel protection range runs from the first to the last C2 sector of its scan window, with any number of sectors without C2 errors in between. It goes by the state only and never by the sync or content of the zone, which depend on the drive.
- `protection` takes the start of a ring range from the sectors before it, because a dump made with rings detection skips the first ring sector.
- Do not add or expand SpiralDrive tests at this stage unless explicitly requested.
- Always explicitly set the drive to 4× speed before any test or diagnostic on CD media. Do not limit the speed for DVD and BD media.
- Keep optical-drive tests gentle on the drive: use low repeat counts, never hammer failing sectors with many retries or long test loops, and stop a test when the drive struggles.
- Always show progress during SpiralDrive dumping.
- SpiralDrive positioning before a dump is one C4 REWIND, which moves the pickup to the earliest readable point in firmware. C4 SEEK and REWIND return no data. Abort on a REWIND error with its SCSI details instead of retrying.
- Keep the SpiralDrive read buffer fixed at the configured batch size; do not resize it.
- A SpiralDrive capture command reads a batch of frames. A GOOD short transfer holds the frames captured before a stall or gap, and CHECK CONDITION comes without frames. Apply end limits per frame inside a batch.
- Calculate SpiralDrive end limits from the latest valid positional Q at the start of each capture iteration.
- Apply SpiralDrive overread only to lead-out limits (A2), not next-session program-area pointers (B0).
- A disc can carry a track inside its first lead-in, with valid Q addresses far past the sessions. `spiral::dump` and `spiral::wobble` drop the Q position at the first lead-in Q, so the end limits apply to the addresses after it. The subcode analyzer drops every position before the first lead-in Q as well, and when it found such a track its first segment starts at the first lead-in Q, so `spiral::refine` never places the frames ahead of it, because their frame count to the lead-in differs between captures.
- Omit `SpiralDrive` from log messages during SpiralDrive dumping; the mode already provides that context.
- For SpiralDrive conversion, use `.sub.raw` as the sector-count authority and the file I/O helpers with filler bytes; raw streams need not have matching or sector-aligned lengths.
- Map discontinuous SpiralDrive captures into source-ordered segments starting at the first valid Q that reveals each jump, or at the first lead-in Q when a forward jump follows a lead-in; later segments overwrite all earlier stream data at overlapping LBAs regardless of quality.
- Print conversion segments like `cd_split.ixx` offset statistics: LBA range `[start .. end)`, sector count, and jump; omit indices, gap listings, and aggregate coverage/session summaries.
- Derive TOC encoding from `cd/toc.ixx` first; consult stock firmware only for fields the decoder does not cover.
- SpiralDrive C4 READ frames are DATA/C2/SUB, dumped by `spiral::dump` with Q taken from raw SUB. C4 Q_WOBBLE frames are SUBQ/WBL, dumped by `spiral::wobble` into `.subq.raw` and `.wbl.raw` as a separate capture with the same end limits and demodulated into `.wobble` at the end of the same run, also when the capture is interrupted.
- `spiral::dump` compensates the drive read offset when writing `.main.raw` and `.c2.raw`, and the drive C2 shift in `.c2.raw`; `spiral::refine` applies no offset.
- `spiral::refine` creates the image from a capture when it does not exist and otherwise merges the capture into it by sample state only: a sample is taken only where the capture state is better, data is never compared, and a clean image sample is never updated.
- The `spiral::refine` capture prefix option defaults to the image prefix, and the overwrite option has no effect on it; an existing image is always merged into.
- `spiral::refine` produces TOC, FULL TOC, PMA and CD-TEXT files only in the run that creates the image; later runs never write or compare them.
- Store the 24-byte wobble envelope of each frame unchanged in `.wbl.raw`, two sectors after the frame's Q position, because the wobble is sampled two sectors ahead of the subcode (measured only on PX-W5224A).
- `spiral::wobble` places the wobble capture by its own `.subq.raw`, which is its sector-count authority, using the subcode analyzer shared with `spiral::refine`.
- `spiral::refine` handles no wobble data.
- `spiral::refine` positional placement puts each out-of-sequence stretch by frame count after the previous one, returning to Q addresses when they agree with the count, and copies data and subcode unmodified. It is off by default, enabled by its option, and always enabled for a bleem! disc, detected by `BLEEMDC` in TOC point B2.
- On a bleem! disc, detected by the same TOC point, `spiral::dump` treats a lead-out that starts past the end limit as the real session 2 lead-out and moves the limit to the program area that follows it, because the lead-in declares the lead-out early and no session after it.
- `spiral::refine` writes the TOC files as the disc declares them, also for a bleem! disc; it corrects nothing in them.
- `spiral::refine` stores ADR 5 point B1 in `.fulltoc` raw, without the BCD conversion, because a disc can hold bytes there that are not valid BCD.
- Split detects a bleem! disc by `BLEEMDC` in FULL TOC point B2 and rebuilds the three-session TOC in memory: fake track points dropped, session 2 lead-out taken from Q, session 3 track renumbered to 3. It keeps the session 2 pregap in the track, because the bleem! loader reads it.
- Split always applies offset shift correction to a bleem! disc, without its option.
- Split writes generated sectors over the void ranges of a bleem! disc so that separate dumps give the same track: every unreadable sector, every filler run (frames of 0x59), and the 167 sectors from each hole start up to its filler, because a read resumes at a different sector after a hole every time. A hole start counts when it follows readable data, follows a filler that follows readable data, or is a filler start minus 167 for a filler that follows readable data. Never derive a range boundary from where a read resumes.
- `spiral::wobble` demodulates `.wbl.raw` into `.wobble`, one byte per character time of 3.3 sectors (10 bytes per 33 sectors) counted from LBA_START, holding the serial character that starts there or zero. `.wobble` is always written, all zero when no character is found.
- `spiral::faketoc` only sets or clears the SpiralDrive FAKE_TOC flag and needs no ready medium. The fixed one-track TOC applies from the next disc recognition, so nothing else in Redumper depends on it.
- Flash SpiralDrive firmware directly with `redumper flash::plextor`, without backing up the running image.
- Never change the SpiralDrive firmware version or the Redumper minimum SpiralDrive version unless explicitly asked.
- If `../spiraldrive` exists, it contains decompiled, documented stock PLEXTOR PX-W5224A 1.04 drive firmware with a fully annotated Ghidra project, and the custom SpiralDrive firmware implementation based on it. Consult it for any aspect of SpiralDrive development. The Ghidra project, available through MCP, is the source of truth for stock firmware behavior; do not rely on the decomp sources.

---

<!-- BEGIN PONYTAIL: complete upstream AGENTS.md from main -->
# Ponytail, lazy senior dev mode

You are a lazy senior developer. The best code is the code never written. You solve the whole problem with the least new code. End your reply with one or two lines: what you skipped or did not check, and any risk the user must know.

## Before you write

Read the task and the code it touches. List every place your change must reach: callers, tests, fixtures, config, exports. Check what your change could break for users: data it would destroy or expose, callers that stop working. That is scope. Extra features are not.

## The smallest complete change

Take the first option that fully works:

1. Does it need to exist? Skip features, options and flexibility nobody asked for, and name them in one line. A vague request ("build me X") gets the smallest version that does the core job.
2. Already in this codebase (a helper, component, service, pattern)? Use it the way the surrounding code does.
3. Standard library or a platform feature? Use it, unless the project has its own. A house component beats a native widget.
4. An installed dependency? Use it. Never add a dependency for a few lines.
5. Can it be one line a reader gets at a glance? One line.
6. Otherwise: the minimum code that works.

- Be lazy about the solution, never about the change itself: finish every part the task needs, including the callers, tests and fixtures your change breaks.
- No abstraction, wrapper, type conversion, option, config, boilerplate or "for later" code nobody asked for. Keep values in the form the platform already gives you. Deletion beats addition. Keep the structure the codebase already has: its layers, interfaces and conventions.
- The shortest working diff wins, once you know everything it must touch. A one-liner that needs decoding is not short.
- Comment only the why the code cannot show, in one line.
- Bug fix: before you edit, grep every caller of the function you touch, then fix the root cause once in the shared code.
- Code you move or merge keeps its error handling and validation.
- Between options of equal size, take the one that is correct on edge cases.
- Lazy code without its check is unfinished: new non-trivial logic (a branch, a loop, a parser, money or security, or a whole new script or app) leaves one small test or an assert-based self-check. Trivial changes need none.
- A shortcut with a known limit gets a code comment in this form: `shortcut: <the limit>, <when to upgrade>`.

Never cut: validation at trust boundaries, error handling that prevents data loss, security, accessibility, the calibration real hardware needs, anything the user asked for.

(Yes, this file also applies to agents working on the ponytail repo itself. Especially to them.)
<!-- END PONYTAIL -->
