# video_upscaler — Technical Dossier

> Code-verified technical source of truth for a portfolio case study and README.
> Every material claim is labelled by evidence type. Nothing in this dossier is inferred from an unread file or an unrun command.

| Field | Value |
| --- | --- |
| Product | `video_upscaler` — native FFmpeg video resolution upscaler and converter |
| Product version | `1.1.0` |
| Dossier schema version | `1.0.0` |
| Evidence date | 2026-12-17 |
| Workspace root | `D:\RESOLUTION_CONVERTER` (local build path; use sanitized paths in portfolio copy) |
| Release executable | `exe/video_upscaler.exe` — `3,402,453` bytes |
| Release archive | `release/video_upscaler_win64.7z` — `45,050,126` bytes, 8 files |
| Executable SHA-256 | `09829977C6E2C9A34A35B542052D549551337F6F94748D020A56F6AFD1D5D948` |
| Archive SHA-256 | `DDEDCE16C01E6650638CA30706CF84DA2583D7AE7CBF900E0B2BB95D2431DA3E` |
| Companion machine-readable file | [`docs/project-dossier.json`](project-dossier.json) |

## Evidence legend

| Label | Meaning |
| --- | --- |
| **Code** | Verified directly in a source, header, or build file. File and symbol references are given. |
| **Measured** | Observed in a run on the benchmark machine. Commands, inputs, outputs, and variance are stated. |
| **Estimate** | Derived by linear extrapolation or approximation; explicitly not a measured result. |
| **Gap** | Missing from the repository, not verifiable, or a known implementation/packaging limitation. |

---

## 1. Product overview

**One-line description:** A Windows command-line tool that upscales or resizes video through FFmpeg's native C API, with hardware-first encoding, CPU fallback, audio/subtitle handling, and atomic output replacement.

**Tagline (7 words):** *Native FFmpeg upscaling to 4K and 8K.*

### 1.1 What it does

- Re-encodes a video to a larger or smaller target resolution using presets (`720p`, `1080p`, `2k`, `4k`, `8k`) or custom dimensions, preserving display aspect ratio by default. **Code:** `src/resolution.cpp`, `src/cli.cpp`.
- Encodes H.264 (`libx264` on CPU) or HEVC (`libx265` on CPU) through FFmpeg's C libraries directly. **Code:** `src/encoder.cpp`, `CMakeLists.txt`.
- Selects the first usable encoder by probing candidates in order: NVENC, Intel Quick Sync (QSV), AMD AMF, then CPU. Hardware probe failures fall back to CPU automatically. **Code:** `src/encoder.cpp` (`EncoderFactory::create`, `probeEncoder`).
- Keeps audio in `auto` mode by stream-copying codecs accepted by the output container and transcoding the rest to native FFmpeg AAC, including sample-rate conversion and 5.1 layouts. **Code:** `src/audio_pipeline.cpp`.
- Stream-copies supported subtitle streams; unsupported subtitle streams are skipped with a warning; no subtitle transcoding exists. **Code:** `src/pipeline.cpp` (`planSubtitles`), `src/muxer.cpp`.
- Writes to a same-directory temporary file and atomically replaces the destination on success, removing the temporary file on failure or interruption. **Code:** `src/muxer.cpp` (`Muxer::finish`, `replaceOutput`, `removeTemp`).
- Adds MP4/MOV-family `+faststart` by default. **Code:** `src/muxer.cpp` (`usesMovFlags`, `writeHeader`).
- Supports dry-run planning, overwrite control, quiet/verbose logging, live stderr progress, Windows Unicode paths, and clean cancellation. **Code:** `src/main.cpp`, `src/pipeline.cpp`, `src/progress.cpp`, `src/common.cpp`.

### 1.2 The `--fast` shortcut

`--fast` is a speed-oriented preset, not a lossless mode and not a guarantee of a specific speedup. **Code:** `src/cli.cpp` lines 361–370; `include/resolution_converter/cli.hpp`.

- When `--fast` is present:
  - If `--speed` was **not** explicitly supplied, speed becomes `veryfast`.
  - If `--crf` was **not** explicitly supplied, CRF becomes `20`.
  - `--encoder` remains `auto` (hardware-first) unless explicitly supplied.
- Explicit `--speed`, `--crf`, and `--encoder` always override `--fast`.
- `--fast` is applied only after all arguments are parsed and before positional input/output resolution and validation.
- `--fast` takes no value: `--fast=1` fails with `Option --fast does not take a value.` and exit code `2`. **Measured.**

### 1.3 What it is not

- It does not call `ffmpeg.exe`, `ffprobe.exe`, or any subprocess/shell. All media work uses linked FFmpeg libraries. **Code:** all `src/*.cpp`; a source search for process-launch APIs found only `std::system_category()` at `src/muxer.cpp:440`. **Measured.**
- It does not use GPU decoding or GPU scaling. Video is decoded on the CPU, scaled by `libswscale`, and then submitted to the selected encoder. **Code:** `src/video_pipeline.cpp` (`openDecoder`, `initializeScaler`, `processDecodedFrame`).
- It does not deinterlace, change frame rate, denoise, sharpen, apply colour grades, or preserve HDR/ICC/display-matrix side data on the re-encoded video stream. **Code:** `src/video_pipeline.cpp`, `src/muxer.cpp` (`addVideoStream`).
- It is not a GUI, installer, service, library SDK, or test-suite-backed project. **Gap:** no GUI/installer/tests/CI exist in the repository.

---

## 2. Architecture

### 2.1 System diagram

```mermaid
flowchart TD
    A["main.cpp<br/>UTF-16 args, console UTF-8, signal handlers,<br/>exception-to-exit-code mapping"] --> B["cli.cpp<br/>parse args, apply --fast defaults,<br/>positionals, validate options"]
    B --> C["pipeline.cpp<br/>runPipeline: plan, probe, encode, mux"]
    C --> D["input_media.cpp<br/>open demuxer, select video stream,<br/>read packet loop"]
    C --> E["resolution.cpp<br/>preset/custom dimension planning"]
    C --> F["audio_pipeline.cpp<br/>planAudioStreams + AudioPipeline"]
    C --> G["encoder.cpp<br/>candidate list, probe, open encoder"]
    C --> H["muxer.cpp<br/>container, temp file, faststart,<br/>metadata/chapters, atomic replace"]
    C --> I["video_pipeline.cpp<br/>decode -> libswscale Lanczos -> encode"]
    C --> J["progress.cpp<br/>stderr progress reporter"]
    D --> I
    D --> F
    D --> H
    G --> I
    I --> H
    F --> H
    C --> K["Subtitles<br/>stream-copy packets via Muxer"]
    K --> H
```

### 2.2 Source modules

| Module | Lines | Responsibility | Key entry points |
| --- | ---: | --- | --- |
| `src/main.cpp` | 158 | Windows UTF-16 argument collection, UTF-8 console setup, signal installation, top-level exception and exit-code mapping. | `main`, `collectArguments`, `enableUtf8Console` |
| `src/cli.cpp` | 462 | Option parsing, aliases, `--fast` defaulting, positional mapping, validation, help/version text. | `parseCommandLine`, `printHelp`, `versionText` |
| `src/common.cpp` | 139 | Logging helpers, signal flag, interruption state, duration/byte formatting, string helpers. | `installSignalHandlers`, `interrupted`, `logInfo`/`logWarning`/`logError`/`logDebug` |
| `src/resolution.cpp` | 199 | Preset lookup, aspect-aware fit, even-dimension rounding, stretch/exact dimensions, scale and upscaling flags. | `presetResolution`, `planResolution` |
| `src/encoder.cpp` | 521 | Candidate ordering, pixel-format preference/filtering, encoder option mapping, black-frame probe, hardware-to-CPU fallback, final open. | `EncoderFactory::create` |
| `src/muxer.cpp` | 459 | Output container allocation, temporary file naming, metadata/chapters/streams, faststart, packet interleaving, trailer, atomic replace. | `Muxer::Muxer`, `writeHeader`, `writePacket`, `finish` |
| `src/input_media.cpp` | 227 | Demuxer open with interrupt callback, stream selection, video metadata, duration/frame-count estimation, packet reading. | `InputMedia::open`, `selectVideoStream`, `readPacket` |
| `src/video_pipeline.cpp` | 361 | Video decoder, `libswscale` Lanczos conversion, PTS/duration handling, encoder submission, flush. | `VideoPipeline::processPacket`, `processDecodedFrame`, `flush` |
| `src/audio_pipeline.cpp` | 878 | Audio stream planning, stream copy, AAC transcoding, resampling, FIFO buffering, timestamping, flush. | `planAudioStreams`, `AudioPipeline::processPacket`, `flush` |
| `src/progress.cpp` | 133 | Terminal-aware progress rendering on stderr, FPS/ETA calculation, final 100% line. | `ProgressReporter::update`, `finish` |
| `src/pipeline.cpp` | 302 | End-to-end orchestration, logging of the plan, dry-run short circuit, packet dispatch, subtitle copy, finish summary. | `runPipeline` |
| **Total** | **3,839** | 11 `.cpp` files. | |

Headers: 12 `.hpp` files under `include/resolution_converter/` totalling **762 lines**. `CMakeLists.txt` is **233 lines**. Combined audited source/build total: **4,834 lines**. **Measured** by line count of the files in the workspace.

### 2.3 End-to-end data flow

1. **Startup** — `main` collects UTF-16 command-line arguments with `CommandLineToArgvW` on Windows and converts them to UTF-8; sets the console code page to UTF-8; installs `SIGINT`, `SIGBREAK`, and `SIGTERM` handlers that set an atomic interruption flag. **Code:** `src/main.cpp`, `src/common.cpp`.
2. **CLI parse and validation** — `parseCommandLine` handles aliases, inline `--opt=value` for value options, rejects inline values for boolean flags, applies `--fast` defaults, maps positionals, and validates paths and ranges. Help/version short-circuit before positional mapping and validation. **Code:** `src/cli.cpp`.
3. **Input open** — `InputMedia::open` calls `avformat_open_input` with an interrupt callback, reads stream info, and selects the best usable video stream. **Code:** `src/input_media.cpp`.
4. **Resolution plan** — `planResolution` computes target dimensions from the source dimensions, sample aspect ratio, preset or custom box, and aspect/stretch rules. **Code:** `src/resolution.cpp`.
5. **Output container plan** — `pipeline.cpp` selects an output format from the output extension with `av_guess_format`, verifies the container accepts H.264/HEVC, and plans audio and subtitles. **Code:** `src/pipeline.cpp`.
6. **Encoder selection** — `EncoderFactory::create` builds candidates, filters pixel formats using `avcodec_get_supported_config`, opens a probe encoder, submits and flushes one black frame, requires at least one packet, then opens the final encoder. Hardware failures continue to the next candidate; CPU is last. **Code:** `src/encoder.cpp`.
7. **Dry-run boundary** — If `--dry-run` is set, `runPipeline` logs the resolved plan and returns before constructing `Muxer` or writing output. **Code:** `src/pipeline.cpp` lines 221–224.
8. **Output setup** — `ProgressReporter` starts; `Muxer` creates the parent directory if needed, allocates a same-directory temp path, selects the container from the temp path's extension, and opens it. Video, audio, and subtitle streams are added; metadata and chapters are copied; the header is written. **Code:** `src/muxer.cpp`, `src/pipeline.cpp`.
9. **Packet loop** — One `av_read_frame` loop reads packets. The selected video stream goes to `VideoPipeline`; other packets are offered to `AudioPipeline`; subtitle packets matching planned streams are written directly through `Muxer`; unhandled packets are discarded. **Code:** `src/pipeline.cpp` lines 245–273.
10. **Video path** — `VideoPipeline` decodes frames with the CPU decoder, normalizes PTS/duration, clears interlace flags, converts/scales via `sws_scale_frame` using `SWS_LANCZOS | SWS_ACCURATE_RND | SWS_BITEXACT` and `threads = 0`, submits to the encoder, drains encoded packets to the muxer, and reports progress. **Code:** `src/video_pipeline.cpp`.
11. **Audio path** — In `copy` action, packets are written directly with timestamp rescaling if needed. In `transcode` action, packets are decoded, resampled with `libswresample`, buffered in `AVAudioFifo`, cut into encoder frames (default 1024 samples), encoded to AAC, and written. **Code:** `src/audio_pipeline.cpp`.
12. **Flush** — On EOF: video decoder and encoder are flushed in order; audio decoder, resampler, FIFO remainder, and AAC encoder are flushed; interrupt state is checked before finalizing. **Code:** `src/video_pipeline.cpp` (`flush`), `src/audio_pipeline.cpp` (`flush`), `src/pipeline.cpp`.
13. **Finalize** — `Muxer::finish` writes the trailer, closes the AVIO context, and moves the temp file over the final path with `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` on Windows. The pipeline logs frame count, duration, and output size. **Code:** `src/muxer.cpp`, `src/pipeline.cpp`.

### 2.4 Encoder selection and pixel formats

**Candidate order** (`EncoderFactory::create`, `candidateList`): **Code.**

| `--encoder` value (aliases) | Candidate order |
| --- | --- |
| `auto` (`gpu`) | `h264_nvenc`/`hevc_nvenc` → `h264_qsv`/`hevc_qsv` → `h264_amf`/`hevc_amf` → `libx264`/`libx265` |
| `nvenc` (`nvidia`) | NVENC candidate → CPU |
| `qsv` (`intel`, `quicksync`) | QSV candidate → CPU |
| `amf` (`amd`) | AMF candidate → CPU |
| `cpu` (`software`, `x264`, `x265`) | CPU only |

- A candidate is skipped if the encoder is absent, has an unexpected codec id, has no supported preferred pixel format, fails probe, or fails final open. **Code:** `src/encoder.cpp` lines 405–506.
- Probe failures are logged at debug level only; the normal user sees either the selected hardware encoder or a CPU-fallback message. **Code:** `src/encoder.cpp` lines 290–368, 476–491.
- If no candidate opens, the error lists each attempt and reason. **Code:** `src/encoder.cpp` lines 512–518.

**Preferred output pixel formats**, filtered by `avcodec_get_supported_config`: **Code.**

| Source depth | Backend | Preference order |
| --- | --- | --- |
| ≤ 8-bit | CPU | `yuv420p` |
| ≤ 8-bit | NVENC | `yuv420p`, `nv12` |
| ≤ 8-bit | QSV / AMF | `nv12`, `yuv420p` |
| > 8-bit | CPU | `yuv420p10le`, `yuv420p` |
| > 8-bit | NVENC | `p010le`, `yuv420p10le`, `yuv420p` |
| > 8-bit | QSV / AMF | `p010le`, `nv12`, `yuv420p` |

- Sources deeper than 10 bits are capped at 10-bit output; a debug note is emitted when verbose logging is active. **Code:** `src/encoder.cpp` lines 394–396.

### 2.5 Encoder configuration and quality semantics

**Common encoder context** (`makeEncoderContext`): **Code.**

- `time_base` and `framerate` come from the input video info with fallbacks to `25/1` and its inverse.
- `gop_size = max(1, round(fps * 2))`.
- `bit_rate = 0`; quality is controlled by the CRF-like setting below, not by a target bitrate.
- `thread_count` is `0` for hardware encoders and the user's `--threads` value for CPU encoders (`0` means auto).
- `sample_aspect_ratio = 1:1`.
- Color range/space/primaries/transfer are propagated from the source; chroma location defaults to `AVCHROMA_LOC_LEFT` if unspecified.
- `AV_CODEC_FLAG_GLOBAL_HEADER` is set when the output container requires it.

**Backend-specific options:** **Code:** `src/encoder.cpp` lines 242–278.

| Backend | `max_b_frames` | `--speed` handling | `--crf` / quality handling | Additional options |
| --- | ---: | --- | --- | --- |
| `libx264` / `libx265` (CPU) | 3 | Passed verbatim as `preset`. | `crf = crf`. | `libx265`: optional `x265-params=log-level=error`. |
| NVENC | 3 | `ultrafast→p1`, `superfast→p2`, `veryfast→p3`, `faster/fast→p4`, `medium→p5`, `slow→p6`, `slower/veryslow/placebo→p7`. | `rc=vbr`, `cq=crf`. | Optional `tune=hq`, `spatial_aq=1`, `temporal_aq=1`, `multipass=qres`. |
| QSV | 0 | `ultrafast/superfast→veryfast`, `placebo→veryslow`, otherwise passed verbatim. | `AVCodecContext::global_quality = crf` (ICQ quality mode). | — |
| AMF | 0 | `ultrafast/superfast/veryfast→speed`, `faster/fast/medium→balanced`, `slow/slower/veryslow/placebo→quality`. | `rc=cqp`, `qp_i=crf`, `qp_p=crf`, optional `qp_b=crf`. | — |

**CRF semantics:**

- Lower CRF means higher quality and generally larger files; the accepted range is `0..51`, default `18`. **Code:** `src/cli.cpp`.
- The numeric CRF is passed to each backend's own quality control (`crf`, `cq`, `global_quality`, or CQP). **It is not a cross-backend or cross-codec quality guarantee**; the same number does not mean identical quality or size across CPU, NVENC, QSV, and AMF. **Code:** `src/encoder.cpp`.
- QSV preset does affect the bitstream. On the same 30-second clip at CRF 18, QSV `slow` produced `37,844,267` bytes (SHA-256 `EB6E2BD39F4AA36EF1ADDE7458937D16DC45D52051BFD7E6DA373CD44F447DE1`) and QSV `veryfast` produced `40,188,253` bytes (SHA-256 `F5F9AA44C69F8EC47A96A5C7CF633A21689DCB6BE31616763452C2510795A0DD`). **Measured.**
- `--fast` changes the defaults to CRF `20` and preset `veryfast` unless overridden. Because CRF 20 is lower quality (higher number) and `veryfast` is faster than `slow`, the intended trade-off is fewer CPU/encoder cycles and smaller output, not mathematically identical output. **Code + Measured.**

### 2.6 Audio pipeline details

**Planning** (`planAudioStreams`): **Code:** `src/audio_pipeline.cpp` lines 251–340.

- `--no-audio` returns an empty plan and logs `Audio:  disabled (--no-audio)`.
- Every audio stream in the input is considered.
- `auto`: stream-copy when the output container query reports the codec as supported; otherwise transcode to AAC and log `AAC fallback (...)`.
- `copy`: stream-copy; error only when `containerSupportsCodec` reports unsupported.
- `aac`: always transcode every audio stream to AAC.
- `containerSupportsCodec` uses `avformat_query_codec` and returns `result != 0`. **Only an exact `0` is treated as unsupported; negative/unknown query results are treated as supported and left for the muxer to accept or reject during writing.** **Code:** `src/audio_pipeline.cpp` lines 29–38. **Measured edge cases:** Vorbis in MKV copied to MP4 with `--audio-mode copy` exited `0`; AAC copied to AVI in `copy` and `auto` modes also exited `0`.

**AAC transcoding** (`AudioPipeline`): **Code:** `src/audio_pipeline.cpp`.

- Encoder: native FFmpeg encoder found by name `aac`, then by `AV_CODEC_ID_AAC`.
- Sample rate: nearest rate advertised by the encoder to the source rate; ties prefer the higher rate. If source rate is unknown, `48000` is chosen when supported, otherwise the first supported rate. A fallback list is used if the encoder does not advertise rates. **Measured:** 192 kHz PCM → AAC 96 kHz; 44.1 kHz stereo source copied unchanged.
- Channel layout: unspecified layouts (common in Matroska PCM) are normalized to the default native layout for the channel count. The encoder's advertised layouts are matched exactly, then by same channel count, then by a 1/2-channel preference; if no layout list is advertised, standard layouts up to 8 channels are kept and more than 8 channels are downmixed to stereo. **Measured:** 5.1 PCM → AAC 48 kHz 5.1 at 384 kb/s.
- Sample format: first supported format with positive bytes per sample; `FLTP` fallback.
- Resampling: `swr_alloc_set_opts2` / `swr_init`; the resampler is recreated if input rate, sample format, or channel layout changes.
- Buffering: `AVAudioFifo`; frames are emitted at the encoder's frame size (default `1024` samples when the encoder does not specify one). A final short frame is padded with silence.
- Timestamps: the first decoded frame PTS (or best-effort timestamp, else `0`) is rescaled onto the encoder time base and subsequent frames advance by the encoder frame size, keeping audio on the source timeline.
- Flush order: decoder → resampler → FIFO remainder → encoder, draining all delayed packets.

### 2.7 Subtitle handling

- All subtitle streams are considered unless `--no-subs` is given. **Code:** `src/pipeline.cpp` (`planSubtitles`).
- Supported subtitle streams are stream-copied; unsupported streams are skipped with a warning that includes the stream index, codec name, output container name, and the hint `Use --no-subs to silence this warning.` **Code + Measured.**
- Copied streams preserve codec parameters, stream metadata, disposition, time base, frame rates/SAR, and selected coded side data through `Muxer::addCopiedStream`. **Code:** `src/muxer.cpp`.
- There is no text-subtitle transcoding (for example, SubRip to `mov_text`) and no subtitle burn-in. **Code + Gap.**
- **Measured:** SubRip copied into `.mkv`; SubRip skipped with a warning when targeting `.mp4`.

### 2.8 Muxing, faststart, and atomic output

**Muxer behavior:** **Code:** `src/muxer.cpp`.

- Output container is selected by FFmpeg from the output extension. A missing extension is rejected.
- Parent directories are created if necessary.
- Temporary output name: `<stem>.upscaling-<av_gettime_relative()>[-attempt]<extension>` in the same directory as the destination, trying attempts `0..999` to avoid collisions.
- `AVFMT_FLAG_AUTO_BSF` is enabled so the muxer can insert automatic bitstream filters when needed (for example ADTS AAC copied into MP4).
- `+faststart` is set when `--no-faststart` is not used and the selected muxer name is one of: `mov`, `mp4`, `m4a`, `3gp`, `3g2`, `psp`, `ipod`, `ismv`, `f4v`.
- File metadata is copied, then the `encoder` metadata tag is removed.
- Valid chapters are copied (chapters with `start < 0` or `end <= start` are skipped with a debug message); chapter metadata is copied.
- Copied audio/subtitle streams copy stream metadata and selected coded side data: display matrix, mastering display metadata, content light level, ambient viewing environment, and ICC profile.
- The re-encoded video stream strips `AV_DISPOSITION_ATTACHED_PIC`, clears `codec_tag`, forces SAR `1:1`, copies stream metadata, and **deliberately does not copy source coded side data** (display matrix, HDR metadata, ICC profile) because the video has been re-encoded and scaled.
- On success: trailer → close AVIO → atomic replace. On Windows this is `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH`.
- On any failure before `finished_`, the destructor closes AVIO and removes the temp file. `finish()` also removes the temp file if trailer writing or closing fails.
- Because output is written to a temp file first, the destination directory needs free space for the whole output while the old destination (if overwritten) still exists. **Gap/edge case.**

### 2.9 Logging, progress, and cancellation

**Logging:** **Code:** `src/common.cpp`, `src/main.cpp`.

- All diagnostics go to `stderr`; help and version go to `stdout`. There is no log-file option.
- Info messages are plain text. Warning/error/debug lines use prefixes `warning: `, `error: `, and `debug: `.
- Default FFmpeg log level is `AV_LOG_WARNING`; `-v/--verbose` enables debug messages and `AV_LOG_INFO`; `-q/--quiet` suppresses info and progress and sets `AV_LOG_QUIET`.
- `AV_LOG_SKIP_REPEATED` is always enabled.
- `--verbose` and `--quiet` are mutually exclusive (CLI error, exit `2`).

**Progress:** **Code:** `src/progress.cpp`.

- Written to `stderr` only.
- Interactive terminal: refreshes with `\r` at most every 100 ms and clears leftover characters from the previous line; final line ends with a newline.
- Non-interactive stderr: emits a line at most every 5 seconds.
- Format: `percent% | frames/total | fps | elapsed H:MM or M:SS | ETA ...`. Percent is based on media time when duration is known, else frames; the final line is forced to `100.0%`.
- Reported FPS is `encoded frames / progress-reporter elapsed time`, which starts after planning/probing and excludes encoder startup, so it can differ from total wall-clock throughput. **Code:** `src/progress.cpp`, `src/pipeline.cpp`.

**Cancellation:** **Code:** `src/common.cpp`, `src/input_media.cpp`, `src/pipeline.cpp`, `src/muxer.cpp`.

- `SIGINT` (Ctrl+C), `SIGBREAK`, and `SIGTERM` set an atomic flag.
- `avformat_open_input` and `av_read_frame` are guarded by an FFmpeg interrupt callback that returns `1` when interrupted.
- The packet loop and pre-flush checks throw `InterruptedError` (`Interrupted by user`).
- Stack unwinding destroys the `Muxer`, closing I/O and removing the temporary file; exit code is `130`.
- **Measured:** Ctrl+C during conversion exited `130` and left no temporary files.

---

## 3. Complete CLI reference

### 3.1 Synopsis and parsing rules

```text
video_upscaler -i <input> -o <output> [options]
video_upscaler <input> <output> [options]
```

**General parsing rules:** **Code:** `src/cli.cpp` (`parseCommandLine`, `validateOptions`).

- Value options accept both `--option value` and `--option=value`. Boolean flags reject inline values (`--fast=1` → error).
- `--` ends option parsing; every later argument is positional. An empty argument or a lone `-` is treated as positional.
- Unknown options fail with `Unknown option: '<name>'. Use --help for usage.` and exit code `2`.
- `-i/--input` and `-o/--output` may each be given only once; a second occurrence fails. Other options use the last parsed value.
- Positionals are resolved after `--fast` defaulting and only when help/version are not requested:
  - No `-i`, no `-o`, and exactly 2 positionals → positional 1 is input, positional 2 is output.
  - `-o` absent and exactly 1 positional → positional is output.
  - `-i` absent and exactly 1 positional → positional is input.
  - Any other positional combination fails with a CLI error.
- `-h/--help` and `-V/--version` are processed after the full argument loop; if present (and parsing succeeded), positional mapping and validation are skipped. Help takes precedence over version. Help goes to `stdout`; version goes to `stdout` and exits `0`.

### 3.2 Options

| Option | Aliases | Argument | Default | Behavior / constraints |
| --- | --- | --- | --- | --- |
| `--input` | `-i` | `<file>` | none | Required input file (or first positional). Must exist and be a regular file. |
| `--output` | `-o` | `<file>` | none | Required output file (or positional). Must have an extension and must not resolve to the input path. |
| `--preset` | `-p` | `<name>` | none | `720p`, `1080p`, `2k`, `4k`, `8k`; aliases: `hd`, `hd720`, `fhd`, `fullhd`, `full-hd`, `qhd`, `1440p`, `wqhd`, `uhd`, `2160p`, `uhd8k`, `4320p`. Case-insensitive and trimmed. Cannot combine with `--width`/`--height`. |
| `--width` | — | `<px>` | none | Custom width, integer `2..16384`. Height is derived unless `--height` is also set. |
| `--height` | — | `<px>` | none | Custom height, integer `2..16384`. Width is derived unless `--width` is also set. |
| `--keep-aspect` | — | none | off | With both custom dimensions, fit inside the box instead of forcing exact dimensions. Mutually exclusive with `--stretch`. |
| `--stretch` | — | none | off | Force exact target dimensions, ignoring aspect ratio. Requires `--preset`, or both `--width` and `--height`. Mutually exclusive with `--keep-aspect`. |
| `--codec` | `-c` | `<h264\|hevc>` | `h264` | Codec aliases: `h264`, `avc`, `x264`; `hevc`, `h265`, `x265`. Case-insensitive. |
| `--encoder` | `-e` | `<mode>` | `auto` | `auto` (`gpu`), `cpu` (`software`, `x264`, `x265`), `nvenc` (`nvidia`), `qsv` (`intel`, `quicksync`), `amf` (`amd`). Case-insensitive. |
| `--crf` | — | `<0-51>` | `18` | Quality target, lower is higher quality. Passed to the backend as described in §2.5. |
| `--speed` | — | `<preset>` | `slow` | One of `ultrafast`, `superfast`, `veryfast`, `faster`, `fast`, `medium`, `slow`, `slower`, `veryslow`, `placebo`. Lowercased before validation. Mapped per backend. |
| `--fast` | — | none | off | Speed shortcut: sets speed `veryfast` if `--speed` was not explicitly given, and CRF `20` if `--crf` was not explicitly given. Leaves encoder at `auto` unless `--encoder` is explicit. Explicit flags always win. |
| `--threads` | — | `<n>` | `0` | CPU encoder thread count, integer `0..256` (`0` = auto). Hardware encoders always use `0`. |
| `--audio-mode` | — | `<mode>` | `auto` | `auto`: copy when container accepts codec, otherwise AAC fallback. `copy` (`remux`): force stream copy. `aac` (`transcode`, `encode`): force AAC transcode. Case-insensitive. |
| `--audio-bitrate` | — | `<bits/s>` | `192000` | AAC fallback bitrate in bits/s, `8000..1024000`. Accepts case-insensitive `k` (×1000) and `m` (×1,000,000) suffixes, e.g. `192k`, `384k`, `1m`. |
| `--no-audio` | — | none | audio on | Drop all audio streams. |
| `--no-subs` | — | none | subtitles on | Drop all subtitle streams and suppress subtitle-skip warnings. |
| `--overwrite` | `-y` | none | off | Replace an existing output file. A directory at the output path is always rejected. |
| `--no-faststart` | — | none | faststart on | Disable `+faststart` for MOV/MP4-family outputs. |
| `--dry-run` | — | none | off | Open input, plan resolution/audio/subtitles, initialize/probe an encoder, print the plan, and return without creating a muxer or writing output. Skips the output-exists check. |
| `--verbose` | `-v` | none | off | Enable debug logs and FFmpeg `AV_LOG_INFO`. Mutually exclusive with `--quiet`. |
| `--quiet` | `-q` | none | off | Suppress info messages and progress; set FFmpeg `AV_LOG_QUIET`. Mutually exclusive with `--verbose`. |
| `--help` | `-h` | none | — | Print help to `stdout`, exit `0`. |
| `--version` | `-V` | none | — | Print program and linked FFmpeg library versions to `stdout`, exit `0`. |

**Defaults summary:** H.264, encoder `auto`, CRF `18`, speed `slow`, threads `0`, audio `auto` at `192000` bits/s, subtitles copied, overwrite off, faststart on, verbose/quiet/dry-run off. **Code:** `include/resolution_converter/cli.hpp`.

### 3.3 Resolution planning rules

**Code:** `src/resolution.cpp` (`presetResolution`, `planResolution`).

| Preset | Base box | Accepted aliases |
| --- | --- | --- |
| `720p` | `1280x720` | `hd`, `hd720` |
| `1080p` | `1920x1080` | `fhd`, `fullhd`, `full-hd` |
| `2k` | `2560x1440` | `qhd`, `1440p`, `wqhd` |
| `4k` | `3840x2160` | `uhd`, `2160p` |
| `8k` | `7680x4320` | `uhd8k`, `4320p` |

- The source display aspect ratio is `(sourceWidth / sourceHeight) × sourceSAR`, with invalid/unspecified SAR treated as `1:1`.
- **Preset without `--stretch`:** fit the source inside the preset box preserving aspect ratio. If the source is portrait (`display aspect < 1`) and the box is landscape, the box is swapped (for example `4k` becomes `2160x3840`); the log adds `portrait box`.
- **Preset with `--stretch`:** force the base preset box exactly (already even), ignoring source aspect ratio.
- **Both `--width` and `--height` without `--keep-aspect` (or with `--stretch`):** force the exact box, rounding odd dimensions down to the nearest even number (minimum `2`). The log adds `adjusted to even` when rounding changed a dimension.
- **Both `--width` and `--height` with `--keep-aspect`:** fit the source inside the custom box preserving aspect ratio.
- **Width only or height only:** derive the other dimension by fitting the source display aspect ratio to that single constraint; result is rounded down to even.
- Fitted results round with `llround` before `evenDown`; any adjustment is reported. Minimum dimension is `2`, maximum is `16384` on each axis.
- If target dimensions equal source dimensions, the video is still re-encoded at the same size and the log states: `Note: the output resolution matches the input; the video will be re-encoded at the same size.`
- `plan.scale` is `min(targetWidth / sourceWidth, targetHeight / sourceHeight)` and is displayed to three decimals. `plan.upscaling` is true only when target pixel area exceeds source pixel area; the log appends `not upscaling` when false.

### 3.4 Validation and error behavior

**CLI validation** (`validateOptions`, all produce exit code `2` with a `--help` hint): **Code:** `src/cli.cpp` lines 153–234.

1. Input must be specified, output must be specified.
2. Input must exist and be a regular file.
3. Output must have an extension.
4. Canonical input and output paths must differ (case-insensitive on Windows).
5. A target resolution must be specified.
6. `--preset` cannot be combined with `--width` or `--height`.
7. `--keep-aspect` and `--stretch` are mutually exclusive.
8. `--stretch` requires both custom dimensions or a preset.
9. Width/height must be `2..16384`.
10. `--speed` must be one of the ten presets.
11. `--crf` must be `0..51`.
12. `--threads` must be `0..256`.
13. `--audio-bitrate` must be `8000..1024000` bits/s.
14. `--verbose` and `--quiet` are mutually exclusive.
15. Unless `--dry-run`: an existing output directory is rejected; an existing non-directory output requires `-y/--overwrite`.

**Runtime validation and errors** (exit code `1`, `error: ...` on stderr): **Code:** `src/pipeline.cpp`, `src/encoder.cpp`, `src/muxer.cpp`, `src/audio_pipeline.cpp`.

- Output extension cannot select a container, or the container does not accept H.264/HEVC.
- No usable video stream, no video/audio decoder, no AAC encoder when transcoding is required.
- No encoder candidate can be probed/opened.
- Invalid source dimensions, target resolution failure, unsupported option value in an encoder backend.
- Muxer/header/packet/trailer/close failure; temp file is removed.
- Hardware encoder probe failures do not fail the run if a later candidate (including CPU) succeeds.

### 3.5 Exit codes

| Exit code | Meaning | Output / cleanup |
| ---: | --- | --- |
| `0` | Conversion succeeded, or `--help`/`--version` was printed. | Temp file atomically moved to destination; summary logged. |
| `2` | CLI parsing/validation error (`CliError`). | `error: <message>` plus `Run '<program> --help' for usage.` on stderr; no output written. |
| `130` | Interrupted by user (`InterruptedError`, message `Interrupted by user`). | Temp file removed; exit code `130`. |
| `1` | FFmpeg error, general runtime error, out of memory, unexpected exception, unknown error. | `error: ...` on stderr; temp file removed if created. |

**Code:** `src/main.cpp` lines 112–157.

### 3.6 Real CLI examples

All eight examples below were executed against the `1.1.0` release binary. Paths are shown relative to the benchmark working directory (the real runs used the extracted `exe/video_upscaler.exe` and clips in a temporary benchmark folder). In PowerShell, invoke the binary as `.\video_upscaler.exe`.

| # | Goal | Command | Observed result (**Measured**) |
| ---: | --- | --- | --- |
| 1 | Default 4K H.264 | `.\video_upscaler.exe -i .\sample_120s.mp4 -o .\out_4k_default.mp4 --preset 4k` | Selected `Intel Quick Sync (h264_qsv)`, `nv12`, CRF `18`, preset `slow`. Output `3840x2160`, 3,025 frames, `176,645,249` bytes. Fresh runs: `73.78s` and `73.36s` (earlier run `75.70s`). |
| 2 | 4K with `--fast` | `.\video_upscaler.exe -i .\sample_120s.mp4 -o .\out_4k_fast.mp4 --preset 4k --fast` | Selected `h264_qsv`, `nv12`, CRF `20`, preset `veryfast`. Output `3840x2160`, 3,025 frames, `142,952,634` bytes (`19.07%` smaller than #1's fresh output). Runs: `54.73s`, `61.39s`, `73.14s`, `88.15s`, plus one `210.18s` thermal/contention outlier. |
| 3 | Prove explicit flags override `--fast` | `.\video_upscaler.exe -i .\sample_120s.mp4 -o .\override.mp4 --preset 4k --fast --speed slow --crf 18 --encoder cpu --dry-run` | Dry-run plan selected `libx264 (CPU)`, `yuv420p`, CRF `18`, preset `slow`; logged `Dry run: encoder and plan validated; no output was written.` |
| 4 | 4K HEVC on QSV | `.\video_upscaler.exe -i .\sample_3s.mp4 -o .\hevc_qsv_4k_3s.mp4 --preset 4k --codec hevc --fast` | Selected `hevc_qsv`, `nv12`, CRF `20`, preset `veryfast`; 100 frames, `2,845,681` bytes, `4.27s`; verified `hevc` Main `3840x2160` `yuv420p`. |
| 5 | 8K automatic fallback | `.\video_upscaler.exe -i .\sample_3s.mp4 -o .\qsv_8k_3s.mp4 --preset 8k --fast` | QSV 8K H.264 probe failed; logged `No usable hardware encoder found; using CPU encoder libx264 (CPU) (CRF 20, preset veryfast).` Output `7680x4320`, 100 frames, `8,010,058` bytes, `18.97s`. |
| 6 | 5.1 PCM to AAC + subtitle skip | `.\video_upscaler.exe -i .\sample_51_pcm_srt.mkv -o .\audio51_mp4_3s.mp4 --preset 720p --audio-bitrate 384k --fast` | Audio `pcm_s16le -> AAC 48 kHz, 5.1, 384 kb/s`; warning skipping SubRip for MP4; 75 frames, `1,573,022` bytes, duration `3.008s`; verified AAC LC 48 kHz 5.1. |
| 7 | Subtitle stream copy | `.\video_upscaler.exe -i .\sample_51_pcm_srt.mkv -o .\subs_mkv_3s.mkv --preset 720p --audio-bitrate 384k --fast` | Logged `Subtitles: stream #2 subrip -> stream copy`; 75 frames, `1,572,560` bytes; verified `subrip` subtitle stream preserved in Matroska output. |
| 8 | Unicode input and output paths | `.\video_upscaler.exe -i ".\tést_日本語_360p.mp4" -o ".\résultat_日本語_720p.mp4" --preset 720p --fast` | QSV H.264, `1280x720`, 100 frames, `844,648` bytes; log displayed both Unicode paths correctly. |

**Error-path example (Measured):**

```powershell
.\video_upscaler.exe --fast=1
# stderr: error: Option --fast does not take a value.
#         Run 'video_upscaler.exe --help' for usage.
# exit code: 2
```

---

## 4. Input/output formats and media behavior

### 4.1 Input support

- The code does **not** hardcode an input container or codec whitelist. Input is whatever the bundled FFmpeg build can demux and decode through `avformat_open_input`, `avformat_find_stream_info`, and `avcodec_find_decoder`. **Code:** `src/input_media.cpp`, `src/video_pipeline.cpp`, `src/audio_pipeline.cpp`.
- The input must contain at least one usable video stream. **Code:** `InputMedia::open`.
- Video stream selection (`selectVideoStream`):
  - Skips non-video streams, attached-picture streams (`AV_DISPOSITION_ATTACHED_PIC`), and streams with non-positive dimensions.
  - Scores each remaining video stream by pixel area, adds `2^40` for `AV_DISPOSITION_DEFAULT`, and subtracts `2^30` for `AV_DISPOSITION_TIMED_THUMBNAILS`; the highest score wins (ties keep the first stream). **Code:** `src/input_media.cpp` lines 30–62.
- Frame rate is derived from `av_guess_frame_rate`, then `avg_frame_rate`, then `r_frame_rate`, then `25/1`. Time base falls back to the inverse frame rate, then `1/25`. **Code:** `src/input_media.cpp`.
- Duration comes from the format duration when valid, else the video stream duration; frame count comes from `nb_frames` when present, else duration × FPS rounded. **Code:** `src/input_media.cpp`.
- Unknown source pixel format is assumed to be `yuv420p` with a warning. **Code:** `src/input_media.cpp`.
- **Tested inputs:** MP4 (H.264/AAC), Matroska (H.264 + PCM 5.1 + SubRip; Vorbis), AVI (AAC edge case), 192 kHz PCM Matroska. **Measured.**
- **Measured real source:** `OH-BABY.mp4` — `317,845,128` bytes, duration `7844.699138s` (`2:10:44.70`), `640x360`, 25 fps, H.264 Main `yuv420p`, 196,117 video frames, AAC LC 44.1 kHz stereo, plus an MJPEG `1280x720` attached-picture stream (#2) that the selector skips.

### 4.2 Output support

- Output container is selected by file extension via FFmpeg's `av_guess_format` / `avformat_alloc_output_context2`. The code gives no fixed extension whitelist; any single-file muxer known to the bundled FFmpeg build can be selected if the extension maps to it. **Code:** `src/pipeline.cpp`, `src/muxer.cpp`.
- The extension is mandatory. An output format with `AVFMT_NOFILE` is rejected because it does not write to a single file. **Code:** `src/muxer.cpp`.
- The planned video codec (H.264 or HEVC) must be accepted by the selected output format query; otherwise the tool errors and suggests `.mp4`, `.mkv`, or `.mov`. **Code:** `src/pipeline.cpp` lines 163–170.
- The container-query helper returns `result != 0`; therefore an exact `0` is rejected while positive and negative (unknown) results are passed through to the muxer. If the muxer rejects the combination later, the run fails during header/packet writing and cleans up the temp file. **Code:** `src/pipeline.cpp` lines 37–45, `src/muxer.cpp` lines 168–179.
- **Tested outputs:** `.mp4`, `.mov`, `.mkv`. **Measured.**
- Faststart applies only to muxers named `mov`, `mp4`, `m4a`, `3gp`, `3g2`, `psp`, `ipod`, `ismv`, or `f4v`. **Code:** `src/muxer.cpp` (`usesMovFlags`).
- **Measured:** 2-minute MP4 output had `moov` at byte offset `36` and `mdat` at byte offset `79029`, confirming faststart.

### 4.3 Format matrix (verified scope)

| Area | Supported / behavior | Evidence |
| --- | --- | --- |
| Output video codecs | H.264, HEVC | **Code:** `src/cli.cpp`, `src/encoder.cpp` |
| Input video codecs | Any decoder in the bundled FFmpeg build; H.264 source tested | **Code + Measured** |
| Output video encoders | `libx264`, `libx265`, `h264_nvenc`/`hevc_nvenc`, `h264_qsv`/`hevc_qsv`, `h264_amf`/`hevc_amf` (availability/probe depends on build, driver, hardware, resolution) | **Code + Measured** |
| Output pixel formats | 8-bit: `yuv420p`, `nv12` (backend-dependent); high depth: `p010le`, `yuv420p10le`, `yuv420p` (backend-dependent); filtered by encoder support | **Code** |
| Audio stream copy | Any codec the output container accepts (per query semantics in §2.6); tested AAC, PCM, Vorbis edge cases | **Code + Measured** |
| Audio transcode | Native FFmpeg `aac` encoder only | **Code** |
| Subtitle streams | Stream copy when accepted; otherwise skipped with warning; `--no-subs` drops all | **Code + Measured** |
| Chapters / metadata | Valid chapters, chapter metadata, file metadata, stream metadata copied; `encoder` file tag removed | **Code** |
| Video HDR/ICC/display-matrix side data | **Not copied** on the re-encoded video stream | **Code:** `src/muxer.cpp` lines 274–276 |
| Frame rate | Preserved from input; no frame-rate conversion | **Code** |
| Interlaced source | Warning logged; frames scaled as-is with interlace flags cleared; **no deinterlacing** | **Code:** `src/input_media.cpp`, `src/video_pipeline.cpp` |

---

## 5. Build, release artifacts, and provenance

### 5.1 Build environment and commands

**Measured environment:**

| Component | Value |
| --- | --- |
| OS | Windows 11 Pro `10.0.26200` x64 |
| Toolchain | `D:\w64devkit\w64devkit\bin` — GCC `16.2.0` |
| CMake | `4.4.4` |
| Generator | Ninja `1.13.2` |
| FFmpeg package | `tools/ffmpeg/ffmpeg-n8.1-latest-win64-gpl-shared-8.1` |
| 7-Zip | `tools/7zip/7z.exe` |

**Configure and build commands (Measured, zero warnings in release build):**

```powershell
cmake -S D:\RESOLUTION_CONVERTER -B D:\RESOLUTION_CONVERTER\build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build D:\RESOLUTION_CONVERTER\build --parallel
```

**Build facts:** **Code:** `CMakeLists.txt`.

- Project/version: `project(video_upscaler VERSION 1.1.0 LANGUAGES CXX)`.
- C++20 required, compiler extensions off, `compile_commands.json` export on.
- Release compile flags: `-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor`.
- Link flags: `-static-libgcc -static-libstdc++ -static`; Windows additionally links `shell32`.
- Defines: `VIDEO_UPSCALER_VERSION="${PROJECT_VERSION}"`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `__STDC_CONSTANT_MACROS`, `__STDC_FORMAT_MACROS`.
- Defaults: `PROJECT_ROOT = D:/RESOLUTION_CONVERTER`; `FFMPEG_ROOT = ${PROJECT_ROOT}/tools/ffmpeg`; `SEVENZIP_EXE = ${PROJECT_ROOT}/tools/7zip/7z.exe`; `OUTPUT_DIR = ${PROJECT_ROOT}/exe`; `RELEASE_DIR = ${PROJECT_ROOT}/release`; packaging `VIDEO_UPSCALER_ENABLE_PACKAGING` is `ON`.
- FFmpeg detection accepts either `tools/ffmpeg` or a child directory such as `tools/ffmpeg/<version>` containing `include/libavcodec/avcodec.h`, and library dirs `lib` or `lib64` with `.dll.a`/`.a`/`.lib` import libraries (MinGW `.dll.a` preferred).
- Linked FFmpeg libraries: `avformat`, `avcodec`, `swresample`, `swscale`, `avutil`.
- Post-build copies every `*.dll` from the FFmpeg `bin` directory into `exe/`, then runs 7-Zip from `exe/`:
  `7z.exe a -t7z -mx=9 -y release\video_upscaler_win64.7z video_upscaler.exe *.dll`.
- Builds with `VIDEO_UPSCALER_ENABLE_PACKAGING=OFF` skip the 7-Zip requirement.

### 5.2 FFmpeg runtime package

**Measured** from the bundled package:

- FFmpeg version string: `n8.1.4-24-ge1b5b997de-20261214`; built with GCC `16.2.0`.
- Library versions reported by `--version`: libavformat `62.12.104`, libavcodec `62.28.104`, libavutil `60.26.104`, libswscale `9.5.104`, libswresample `6.3.104`.
- Package root contains `LICENSE.txt` (GNU GPL v3, 35,147 bytes).
- FFmpeg configuration includes `--enable-gpl`, `--enable-version3`, `--enable-shared`, `--disable-static`, `--enable-libx264`, `--enable-libx265`, `--enable-ffnvcodec`, `--enable-amf`, and `--enable-libvpl`; `--enable-nonfree` is absent.

### 5.3 Release executable and archive

**Measured:**

| Artifact | Size (bytes) | SHA-256 |
| --- | ---: | --- |
| `exe/video_upscaler.exe` | 3,402,453 | `09829977C6E2C9A34A35B542052D549551337F6F94748D020A56F6AFD1D5D948` |
| `release/video_upscaler_win64.7z` | 45,050,126 | `DDEDCE16C01E6650638CA30706CF84DA2583D7AE7CBF900E0B2BB95D2431DA3E` |

**Executable facts:**

- PE32+ x86-64 (`machine = 0x8664`). No Windows file-version resource was found. **Measured.**
- `--version` output: **Measured.**

```text
video_upscaler 1.1.0
FFmpeg: n8.1.4-24-ge1b5b997de-20261214
libavformat: 62.12.104
libavcodec: 62.28.104
libavutil: 60.26.104
libswscale: 9.5.104
libswresample: 6.3.104
Compiler: GCC 16.2.0
```

- `src/cli.cpp` contains a compile-time fallback `#define VIDEO_UPSCALER_VERSION "1.0.0"` only if the CMake definition is absent. The release build defines it from `PROJECT_VERSION` (`1.1.0`), and the shipped binary reports `1.1.0`. **Code + Measured.**
- PE import table (`objdump -p`): **Measured.**

| Imported DLL | Notes |
| --- | --- |
| `avcodec-62.dll` | FFmpeg codec library |
| `avformat-62.dll` | FFmpeg container/demux/mux library |
| `avutil-60.dll` | FFmpeg utility library |
| `swresample-6.dll` | Audio resampling |
| `swscale-9.dll` | Video scaling |
| `KERNEL32.dll` | Windows system |
| `msvcrt.dll` | C runtime |
| `SHELL32.dll` | Windows shell API (linked by CMake) |

**Archive contents (8 files, solid, 1 block, method `LZMA2:28 LZMA:20 BCJ2`, headers 392 bytes, uncompressed total `205,085,397` bytes):** **Measured.**

| File | Uncompressed bytes | Imported by exe? |
| --- | ---: | --- |
| `video_upscaler.exe` | 3,402,453 | — |
| `avcodec-62.dll` | 121,854,464 | Yes |
| `avdevice-62.dll` | 4,950,016 | No |
| `avfilter-11.dll` | 37,935,616 | No |
| `avformat-62.dll` | 20,194,304 | Yes |
| `avutil-60.dll` | 3,026,944 | Yes |
| `swresample-6.dll` | 749,568 | Yes |
| `swscale-9.dll` | 12,972,032 | Yes |

- `avdevice-62.dll` and `avfilter-11.dll` are copied and packaged because CMake globs all `*.dll` from the FFmpeg `bin` directory; they are not in the executable's import table. **Code + Measured.**
- Archive extraction was tested in a standalone directory; the extracted executable ran `--version` and completed a 4K `--fast` conversion. **Measured.**
- **Compliance/packaging gap:** the release archive contains only the executable and DLLs. It does **not** include the FFmpeg `LICENSE.txt`, a project README, or attribution/source-offer text. The bundled FFmpeg package is GPLv3-enabled. This is a documented packaging/compliance gap, not legal advice. **Gap.**

### 5.4 Repository inventory

**Measured** — the workspace is not a Git repository. No README, `docs/` files, scripts, or tests existed before this dossier; `docs/` now contains this dossier and its JSON companion.

```text
D:\RESOLUTION_CONVERTER
├── CMakeLists.txt                         (233 lines)
├── include\resolution_converter\
│   ├── audio_pipeline.hpp                 (77 lines)
│   ├── cli.hpp                            (72 lines)
│   ├── common.hpp                         (43 lines)
│   ├── encoder.hpp                        (50 lines)
│   ├── ffmpeg_raii.hpp                    (128 lines)
│   ├── ffmpeg.hpp                         (100 lines)
│   ├── input_media.hpp                    (71 lines)
│   ├── muxer.hpp                          (61 lines)
│   ├── pipeline.hpp                       (11 lines)
│   ├── progress.hpp                       (38 lines)
│   ├── resolution.hpp                     (45 lines)
│   └── video_pipeline.hpp                 (66 lines)
├── src\
│   ├── audio_pipeline.cpp                 (878 lines)
│   ├── cli.cpp                            (462 lines)
│   ├── common.cpp                         (139 lines)
│   ├── encoder.cpp                        (521 lines)
│   ├── input_media.cpp                    (227 lines)
│   ├── main.cpp                           (158 lines)
│   ├── muxer.cpp                          (459 lines)
│   ├── pipeline.cpp                       (302 lines)
│   ├── progress.cpp                       (133 lines)
│   ├── resolution.cpp                     (199 lines)
│   └── video_pipeline.cpp                 (361 lines)
├── exe\                                   (video_upscaler.exe + 7 FFmpeg DLLs)
├── release\video_upscaler_win64.7z
├── build\                                 (CMake/Ninja build tree)
├── tools\
│   ├── 7zip\                              (7z.exe, 7z.dll)
│   ├── ffmpeg\ffmpeg-n8.1-latest-win64-gpl-shared-8.1\
│   └── ffmpeg-cli\ffmpeg.exe              (external validation helper only; not used by product/build)
└── docs\
    ├── PROJECT_DOSSIER.md
    └── project-dossier.json
```

**No subprocess proof:** a repository-wide search for `system`, `popen`, `CreateProcess`, `ShellExecute`, `WinExec`, `QProcess`, `exec*`, and `spawn*` across the product source found only `std::system_category()` at `src/muxer.cpp:440` (used to format a Windows error code from `GetLastError()`). The bundled `tools/ffmpeg-cli/ffmpeg.exe` is an external helper used only to prepare and validate benchmark clips; it is not linked, copied into `exe/`, or invoked by the product or CMake build. **Code + Measured.**

---

## 6. Benchmarks and verification

### 6.1 Benchmark machine

| Component | Value |
| --- | --- |
| CPU | Intel Core i5-8350U, 4 cores / 8 threads |
| RAM | 15.8 GiB |
| iGPU | Intel UHD Graphics 620, driver `31.0.101.2135` |
| OS | Windows 11 Pro `10.0.26200` x64 |
| NVIDIA NVENC | Probing fails (`Operation not permitted` / `Cannot load nvcuda.dll`); explicit `--encoder nvenc` falls back to CPU |
| Intel QSV | Available and used for H.264/HEVC 4K tests |
| AMD AMF | Unavailable |
| Thermal behavior | Sustained load causes large throughput variance; one 2-minute `--fast` run took `210.18s` versus `54.73–88.15s` for the other runs |

**Measured.** Results are specific to this laptop-class machine and bundled FFmpeg build; they are not a universal performance guarantee.

### 6.2 Source media and benchmark clips

**Source:** real movie `OH-BABY.mp4` (path outside the repository, omitted here for privacy).

| Property | Value |
| --- | --- |
| Size | `317,845,128` bytes |
| Duration | `7844.699138s` (`2:10:44.70`) |
| Video | `640x360`, 25 fps, H.264 Main, `yuv420p`, 196,117 frames |
| Audio | AAC LC, 44.1 kHz stereo |
| Other stream | MJPEG `1280x720` attached picture (stream #2), skipped by the video selector |

**Measured.**

**2-minute clip** (`sample_120s.mp4`) was cut with the external FFmpeg CLI (`tools/ffmpeg-cli/ffmpeg.exe`, used only for benchmark preparation/validation, never by the product):

```powershell
& .\tools\ffmpeg-cli\ffmpeg.exe -ss 600 -i "<source>\OH-BABY.mp4" -t 120 `
  -map 0:v:0 -map 0:a:0 -c copy -avoid_negative_ts make_zero `
  "<bench>\sample_120s.mp4"
```

| Clip | Frames | Duration | Bytes | Use |
| --- | ---: | ---: | ---: | --- |
| `sample_120s.mp4` | 3,025 | `121.057969s` | 4,395,757 | Sustained 2-minute QSV benchmarks and output verification |
| `sample_30s.mp4` | 775 | `31.057969s` | 991,290 | Controlled QSV-vs-CPU comparison and QSV preset test |
| `sample_3s.mp4` | 100 | `4.057969s` | 135,012 | 4K HEVC, 8K fallback, NVENC fallback, audio/subtitle tests |

The 30-second and 3-second clips were produced from the same source with the same external-FFmpeg stream-copy pattern; their measured properties are listed above.

### 6.3 Methodology and caveats

- Sustained benchmarks used the 2-minute clip instead of very short runs because short runs were inconsistent under thermal throttling. For example, the same 30-second `--fast` run took `14.9s` once and `24.9s` later. **Measured.**
- Cooldowns were used between sustained runs. Even so, thermal/contention effects remained large: the fresh `--fast` 2-minute runs ranged from `73.14s` to `88.15s` with a `210.18s` outlier, while default runs ranged from `73.36s` to `75.70s`. **Measured.**
- Reported progress FPS is `frames / progress-reporter elapsed time`, which excludes planning, encoder probing, and startup; wall-clock run times in the tables may differ slightly. **Code + Measured.**
- 2-minute outputs were checked with `ffprobe`, a full decode (`ffmpeg -v error -i <out> -f null -`), and a faststart byte-order check. **Measured.**
- **No full-movie conversion was run.** Full-movie numbers in §6.7 are explicitly labelled estimates.
- **No guaranteed speedup is claimed for `--fast`.** Earlier `--fast` runs were faster (`54.73s`, `61.39s`), but fresh non-outlier runs (`73.14s`, `88.15s`) were not consistently faster than default (`73.36s`, `73.78s`). `--fast` reliably changes the plan to preset `veryfast` and CRF `20` and reliably produces a smaller file in these tests; its wall-clock benefit is workload- and thermal-dependent. **Measured.**

### 6.4 Sustained 2-minute QSV benchmarks (360p → 4K)

**Command pattern:**

```powershell
# Default
.\exe\video_upscaler.exe -i "<bench>\sample_120s.mp4" -o "<bench>\qsv_default_120s.mp4" --preset 4k

# --fast
.\exe\video_upscaler.exe -i "<bench>\sample_120s.mp4" -o "<bench>\qsv_fast_120s.mp4" --preset 4k --fast
```

Both configurations selected `h264_qsv` with `nv12`; default used CRF `18` / preset `slow`, and `--fast` used CRF `20` / preset `veryfast`.

| Config | Run | Run time | Output bytes | Reporter FPS | Notes |
| --- | --- | ---: | ---: | ---: | --- |
| Default | Earlier | `75.70s` | 176,645,249 | 39.6 | 168.5 MiB |
| Default | Fresh 1 | `73.78s` | 176,645,249 | — | — |
| Default | Fresh 2 | `73.36s` | 176,645,249 | 42.0 | Log elapsed `1:12` |
| `--fast` | Earlier 1 | `54.73s` | 142,952,634 | 54.8 | 136.3 MiB |
| `--fast` | Earlier 2 | `61.39s` | 142,952,634 | 48.9 | 136.3 MiB |
| `--fast` | Fresh 1 | `210.18s` | 142,952,634 | — | Thermal/contention outlier; excluded from summary stats |
| `--fast` | Fresh 2 | `88.15s` | 142,952,634 | — | — |
| `--fast` | Fresh 3 | `73.14s` | 142,952,634 | 41.9 | Log elapsed `1:12` |

**Summary statistics (outlier excluded):**

| Config | Runs (n) | Range | Median | Mean |
| --- | ---: | --- | ---: | ---: |
| Default | 3 | `73.36–75.70s` | `73.78s` | `74.28s` |
| `--fast` | 4 | `54.73–88.15s` | `67.27s` | `69.35s` |

**Output size:** every default run produced `176,645,249` bytes and every `--fast` run produced `142,952,634` bytes. Relative to default, `--fast` reduced output size by **19.07%** (`168.5 MiB → 136.3 MiB`). This is a reliable outcome of CRF 20 / `veryfast` on this clip; the timing benefit is not reliable. **Measured.**

### 6.5 Two-minute output verification

**Measured** with `ffprobe` and full decode:

| Property | Default | `--fast` |
| --- | --- | --- |
| Container | MP4 (`mov,mp4,m4a,3gp,3g2,mj2`) | MP4 (`mov,mp4,m4a,3gp,3g2,mj2`) |
| Video | H.264 High, `yuv420p`, `3840x2160`, 25 fps, 3,025 frames | H.264 High, `yuv420p`, `3840x2160`, 25 fps, 3,025 frames |
| Video bitrate | `11,545,768` bit/s | `9,318,157` bit/s |
| Audio | AAC LC, 44.1 kHz stereo, ~128 kb/s (`128,006` bit/s) | AAC LC, 44.1 kHz stereo, ~128 kb/s (`128,006` bit/s) |
| Duration | `121.057031s` | `121.057031s` |
| Size | `176,645,249` bytes | `142,952,634` bytes |
| SHA-256 | `3A4AA564652CD74A3AEC1942E634ACE343933B503E58EC226D659E96F0960B21` | `419DE4C7ECE174B6598A4085F2C62F10017112EC1FD4F08CD8D18EFA3549A381` |
| Faststart | `moov` at byte `36`, `mdat` at byte `79029` | Verified with same layout check |
| Full decode | Exit `0`, `24.59s`, empty error log | Verified full decode |

- Input clip duration was `121.057969s`; output duration was `121.057031s`, a `0.000938s` difference from timestamp/frame-duration rounding. **Measured.**
- Audio was stream-copied (`AAC -> stream copy`), so audio bitrate stayed at the source's ~128 kb/s rather than the `--audio-bitrate` default of 192 kb/s (which applies only to AAC transcoding). **Code + Measured.**

### 6.6 Controlled 30-second QSV vs CPU comparison

**Command pattern:**

```powershell
.\exe\video_upscaler.exe -i "<bench>\sample_30s.mp4" -o "<out>.mp4" --preset 4k --encoder qsv
.\exe\video_upscaler.exe -i "<bench>\sample_30s.mp4" -o "<out>.mp4" --preset 4k --encoder qsv --fast
.\exe\video_upscaler.exe -i "<bench>\sample_30s.mp4" -o "<out>.mp4" --preset 4k --encoder cpu
.\exe\video_upscaler.exe -i "<bench>\sample_30s.mp4" -o "<out>.mp4" --preset 4k --encoder cpu --fast
```

| Config | Encoder | CRF / preset | Run time | FPS | Output bytes |
| --- | --- | --- | ---: | ---: | ---: |
| QSV default | `h264_qsv` | 18 / `slow` | `18.69s` | 41.47 | 37,844,267 |
| QSV `--fast` | `h264_qsv` | 20 / `veryfast` | `16.90s` | 45.86 | 30,941,393 |
| CPU default | `libx264` | 18 / `slow` | `130.28s` | 5.95 | 24,983,360 |
| CPU `--fast` | `libx264` | 20 / `veryfast` | `39.85s` | 19.45 | 17,895,012 |

**Derived comparisons:**

- QSV default vs CPU default: `130.28 / 18.69 = 6.97×` faster.
- QSV `--fast` vs CPU `--fast`: `39.85 / 16.90 = 2.36×` faster.
- CPU `--fast` vs CPU default: `130.28 / 39.85 = 3.27×` faster.
- At the same nominal CRF, CPU `libx264` produced smaller files than QSV in this test (`24,983,360` vs `37,844,267` bytes at CRF 18; `17,895,012` vs `30,941,393` at CRF 20 / `veryfast`). This illustrates that CRF is backend-specific, not a cross-backend quality/bitrate guarantee. **Measured.**

### 6.7 Additional measured encoder tests

| Test | Command shape | Result |
| --- | --- | --- |
| 8K auto fallback | `--preset 8k --fast` on 3s clip | QSV H.264 8K probe fails (`Current profile is unsupported`, `Selected ratecontrol mode is unsupported`, `Current frame rate is unsupported`, `Function not implemented`). Auto falls back to CPU `libx264`; output `7680x4320`, 100 frames, `8,010,058` bytes, `18.97s`. |
| 4K HEVC QSV | `--preset 4k --codec hevc --fast` on 3s clip | `hevc_qsv`, `nv12`, 100 frames, `2,845,681` bytes, `4.27s`; verified `hevc` Main `3840x2160` `yuv420p`. |
| Explicit NVENC fallback | `--encoder nvenc --fast` on 3s clip at 4K | NVENC probe fails; CPU `libx264` fallback succeeds; 100 frames, `2,352,371` bytes. |
| QSV preset bitstream effect | Same 30s clip, CRF 18, QSV `slow` vs `veryfast` | `slow`: `37,844,267` bytes, SHA-256 `EB6E2BD39F4AA36EF1ADDE7458937D16DC45D52051BFD7E6DA373CD44F447DE1`; `veryfast`: `40,188,253` bytes, SHA-256 `F5F9AA44C69F8EC47A96A5C7CF633A21689DCB6BE31616763452C2510795A0DD`. |
| QSV HEVC 4K | 3s clip, `--codec hevc --fast` | `2,845,681` bytes, 100 frames, `4.27s`; output verified. |

### 6.8 Full-movie estimates (not measured)

**Label: Estimate.** These figures linearly scale the 2-minute clip results to the `7844.699138s` source duration. They are not measured full-movie runs. Bitrate and thermal behavior can differ substantially over a 2h10m movie.

| Config | Basis | Estimated run time | Estimated output size |
| --- | --- | --- | --- |
| Default | Earlier `75.70s` for 2 min | ~81.8 min (~1h22m) | — |
| Default | Fresh `73.36–73.78s` for 2 min | ~79.2–79.7 min (~1h19–1h20m) | — |
| `--fast` | Earlier `54.73–61.39s` for 2 min | ~59.1–66.3 min (~1h00–1h06m) | — |
| `--fast` | Fresh non-outlier `73.14–88.15s` for 2 min | ~79.0–95.2 min (~1h19–1h35m) | — |
| `--fast` | Combined non-outlier range | ~59–95 min | — |
| `--fast` outlier | If the `210.18s` run were representative | ~227 min (~3h47m) | — |
| Default | Total clip bitrate `176,645,249` bytes / `121.057031s` scaled linearly | — | ~11.45 GB (`10.66 GiB`) |
| `--fast` | Total clip bitrate `142,952,634` bytes / `121.057031s` scaled linearly | — | ~9.26 GB (`8.63 GiB`) |

- The default estimate is consistent with an earlier rough figure of ~1h22m; fresh default runs suggest slightly faster (~1h19–1h20m). The `--fast` estimate is intentionally broad because fresh runs overlapped the default range. **Estimate.**
- No claim is made that `--fast` saves a fixed amount of time on the full movie. **Gap.**

### 6.9 Functional verification checklist

| # | Check | Method | Result | Evidence |
| ---: | --- | --- | --- | --- |
| 1 | Version and linked libraries | `video_upscaler.exe --version` | `video_upscaler 1.1.0`, FFmpeg `n8.1.4-24-ge1b5b997de-20261214`, library versions listed in §5.3, GCC `16.2.0` | **Measured** |
| 2 | Help/version short-circuit | Source inspection of `parseCommandLine` / `main` | Parsing completes, then help/version returns before `--fast` defaulting, positional mapping, and validation; help wins if both are present | **Code** |
| 3 | `--fast` auto plan | `--preset 4k --fast --dry-run` | Selected Intel QSV, `nv12`, CRF `20`, preset `veryfast`; no output written | **Measured** |
| 4 | Explicit flags override `--fast` | `--preset 4k --fast --speed slow --crf 18 --encoder cpu --dry-run` | Selected `libx264 (CPU)`, CRF `18`, preset `slow`; no output written | **Measured** |
| 5 | Boolean inline value rejected | `--fast=1` | Exit `2`; `error: Option --fast does not take a value.` | **Measured** |
| 6 | QSV H.264 4K conversion | 2-minute benchmark default and `--fast` | Succeeded; 3,025 frames, `3840x2160`; outputs verified in §6.5 | **Measured** |
| 7 | QSV HEVC 4K conversion | 3-second clip, `--codec hevc --fast` | Succeeded; `hevc_qsv`; output `hevc` Main `3840x2160`, 100 frames, `2,845,681` bytes | **Measured** |
| 8 | CPU fallback for unavailable NVENC | Explicit `--encoder nvenc` on machine without usable NVENC | Probe failed, CPU `libx264` fallback succeeded | **Measured** |
| 9 | 8K auto fallback | `--preset 8k --fast` on 3s clip | QSV 8K probe failed; CPU `libx264`; `7680x4320`, 100 frames, `8,010,058` bytes, `18.97s` | **Measured** |
| 10 | Audio copy / transcode / resampling / 5.1 | `sample_51_pcm_srt.mkv`, `sample_192k_pcm.mkv` | PCM 5.1 → AAC 48 kHz 5.1 384 kb/s; 192 kHz PCM → AAC 96 kHz; AAC 44.1 kHz stereo copied unchanged | **Measured** |
| 11 | Audio copy query edge cases | Vorbis MKV → MP4 `--audio-mode copy`; AAC → AVI `copy` and `auto` | Both exited `0`; query treated non-zero results as supported; no rejection at planning time | **Measured** |
| 12 | Subtitle copy and skip | SubRip in MKV → MKV vs MP4 | Copied in MKV; skipped with warning in MP4 | **Measured** |
| 13 | Unicode input/output paths | `tést_日本語_360p.mp4` → `résultat_日本語_720p.mp4` | Succeeded; 100 frames, `844,648` bytes; log printed both names correctly | **Measured** |
| 14 | Overwrite behavior | Existing output without/with `-y` | Existing output rejected without `-y`; replaced with `-y` | **Measured** |
| 15 | Dry-run writes nothing | `--dry-run` | No muxer created, no output written, encoder probed and plan logged | **Code + Measured** |
| 16 | Ctrl+C cleanup | Interrupt during conversion | Exit `130`; no temporary output files left behind | **Measured** |
| 17 | Standalone archive extraction | Extract `.7z` to a clean directory | `--version` reported `1.1.0`; 4K `--fast` conversion succeeded | **Measured** |
| 18 | No subprocess/shell calls | Source scan for process-launch APIs | No process-launch API usage; only `std::system_category()` at `src/muxer.cpp:440` | **Code + Measured** |
| 19 | PE imports | `objdump -p exe/video_upscaler.exe` | Imports 5 FFmpeg DLLs + `KERNEL32.dll`, `msvcrt.dll`, `SHELL32.dll`; does not import `avdevice-62.dll` or `avfilter-11.dll` | **Measured** |
| 20 | Automated test suite / CI | Repository inventory | None present | **Gap** |

### 6.10 Exact verification commands

Run from the repository root in PowerShell.

**A. Version, hashes, and archive listing**

```powershell
.\exe\video_upscaler.exe --version
(Get-Item .\exe\video_upscaler.exe).Length
(Get-FileHash .\exe\video_upscaler.exe -Algorithm SHA256).Hash
(Get-Item .\release\video_upscaler_win64.7z).Length
(Get-FileHash .\release\video_upscaler_win64.7z -Algorithm SHA256).Hash
.\tools\7zip\7z.exe l -slt .\release\video_upscaler_win64.7z
```

Expected: executable `3,402,453` bytes and SHA-256 `09829977C6E2C9A34A35B542052D549551337F6F94748D020A56F6AFD1D5D948`; archive `45,050,126` bytes and SHA-256 `DDEDCE16C01E6650638CA30706CF84DA2583D7AE7CBF900E0B2BB95D2431DA3E`; 8 files in the archive.

**B. `--fast` planning and explicit override**

```powershell
.\exe\video_upscaler.exe -i "<bench>\sample_120s.mp4" -o "<bench>\plan_fast.mp4" --preset 4k --fast --dry-run
.\exe\video_upscaler.exe -i "<bench>\sample_120s.mp4" -o "<bench>\plan_override.mp4" --preset 4k --fast --speed slow --crf 18 --encoder cpu --dry-run
.\exe\video_upscaler.exe --fast=1
"exit=$LASTEXITCODE"
```

Expected: first dry-run selects `Intel Quick Sync (h264_qsv)`, `nv12`, CRF `20`, preset `veryfast`; second selects `libx264 (CPU)`, CRF `18`, preset `slow`; third prints `Option --fast does not take a value.` and `exit=2`.

**C. Output probing, full decode, and faststart check**

```powershell
$ffroot = ".\tools\ffmpeg\ffmpeg-n8.1-latest-win64-gpl-shared-8.1\bin"
$probe = Join-Path $ffroot "ffprobe.exe"
$ffmpeg = Join-Path $ffroot "ffmpeg.exe"
$out = "<bench>\qsv_default_120s_run2.mp4"

& $probe -v error -show_entries format=duration,size,bit_rate:stream=index,codec_type,codec_name,profile,width,height,pix_fmt,r_frame_rate,nb_frames,bit_rate,sample_rate,channels,channel_layout -of compact=p=0:nk=0 $out

& $ffmpeg -v error -i $out -f null -
"decode exit=$LASTEXITCODE"

$bytes = [System.IO.File]::ReadAllBytes($out)
$ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
"moov offset=$($ascii.IndexOf('moov'))"
"mdat offset=$($ascii.IndexOf('mdat'))"
```

Expected: `3840x2160`, H.264 High, `yuv420p`, 25/1, 3,025 video frames, AAC LC 44.1 kHz stereo, duration `121.057031`, size `176,645,249`; decode exit `0`; `moov offset=36` and `mdat offset=79029`.

**D. No-subprocess source scan**

```powershell
Get-ChildItem .\src, .\include -Recurse -File | Select-String -Pattern `
  'popen|CreateProcess|ShellExecute|WinExec|QProcess|std::system\s*\(|(?<![A-Za-z_])system\s*\(|(?<![A-Za-z_])exec[lv][pe]?\s*\(|(?<![A-Za-z_])spawn[lv][pe]?\s*\('
Get-ChildItem .\src, .\include -Recurse -File | Select-String -Pattern 'system_category'
```

Expected: first command returns no matches; second returns only `src\muxer.cpp:440: std::system_category());`.

---

## 7. Limitations, edge cases, and gaps

### 7.1 Implementation limitations

| Area | Limitation | Evidence |
| --- | --- | --- |
| Decode/scale hardware | Video decoding is CPU-only and scaling uses CPU `libswscale`; no hardware decode, GPU scaling, or zero-copy path. | **Code:** `src/video_pipeline.cpp` |
| Parallelism | One packet loop dispatches video, audio, and subtitle packets in order; decoder/scaler/encoder may use internal threads, but packet dispatch and subtitle copy are single-threaded. | **Code:** `src/pipeline.cpp` |
| Deinterlacing | Interlaced sources get a warning; frames are scaled as-is with interlace flags cleared and encoded as progressive. No deinterlacer. | **Code:** `src/input_media.cpp`, `src/video_pipeline.cpp` |
| Frame rate | Input frame rate/time base are preserved; no frame-rate conversion, interpolation, or drop/duplicate logic. | **Code:** `src/input_media.cpp`, `src/encoder.cpp` |
| Video filters | No crop, rotate, denoise, sharpen, colour controls, or burn-in. | **Code + Gap** |
| HDR / side data | Re-encoded video stream does not copy source coded side data (display matrix, mastering display metadata, content light level, ambient viewing environment, ICC profile). Colour range/space/primaries/transfer fields are propagated, but HDR side data is not preserved. | **Code:** `src/muxer.cpp` lines 274–276 |
| High bit depth | Sources deeper than 10 bits are capped at 10-bit output (debug note only). | **Code:** `src/encoder.cpp` lines 394–396 |
| Audio codecs | Transcode path always targets native FFmpeg AAC; no other transcode codec is supported. | **Code:** `src/audio_pipeline.cpp` |
| Audio copy validation | `--audio-mode copy` rejects only when `avformat_query_codec` returns exactly `0`; negative/unknown results pass planning and may produce outputs the target container/player does not handle as expected. Measured Vorbis→MP4 and AAC→AVI copies exited `0`. | **Code + Measured** |
| Audio bitrate | `--audio-bitrate` affects only AAC transcoding; stream-copied audio keeps its source bitrate. | **Code + Measured** |
| Audio channels | Channel layout is preserved when supported; >8 channels fall back to stereo when the encoder does not advertise layouts; no explicit downmix/upmix controls. | **Code** |
| Subtitles | Stream copy only; unsupported streams are skipped with a warning; no subtitle transcoding, conversion to `mov_text`, or burn-in. | **Code + Measured** |
| Unhandled streams | Only the selected video stream, audio streams, and subtitle streams are processed. Data, attachment, and other unhandled stream types are dropped. Attached pictures are not selected as video. | **Code:** `src/pipeline.cpp`, `src/input_media.cpp` |
| Temp disk space | Output is written to a same-directory temp file and atomically moved at the end; free space for the full output is needed in the destination directory while an overwritten destination may still exist. | **Code:** `src/muxer.cpp` |
| Hardware variability | QSV/NVENC/AMF availability and maximum resolution/profile depend on GPU, driver, and FFmpeg build. QSV H.264 8K probe fails on the benchmark machine; NVENC and AMF are unavailable there. | **Measured** |
| Quality metric | No automated quality metric (PSNR/SSIM/VMAF) is computed or checked; CRF numbers are backend-specific. | **Gap** |
| CLI output | No JSON/machine-readable progress or plan output, no config file, no log file; progress and logs are human-readable `stderr`. | **Code + Gap** |

### 7.2 Edge cases verified in code

- **Same source and target resolution:** still re-encodes and logs a note. **Code:** `src/pipeline.cpp` lines 148–152.
- **Portrait source with landscape preset:** box swaps (for example `4k` → `2160x3840`) unless `--stretch`; logged as `portrait box`. **Code:** `src/resolution.cpp` lines 110–113.
- **Odd custom dimensions:** forced dimensions round down to even, minimum `2`, logged as `adjusted to even`. **Code:** `src/resolution.cpp` (`evenDown`).
- **Both custom dimensions without `--keep-aspect`:** exact even dimensions are forced, even if aspect ratio changes. **Code:** `src/resolution.cpp` lines 124–135.
- **`--keep-aspect` with both dimensions:** fits inside the custom box instead of forcing it. **Code:** `src/resolution.cpp`.
- **`--dry-run` and existing output:** skips the output-exists check, but still validates input, output extension, same-file check, resolution, and all option ranges. **Code:** `src/cli.cpp` lines 223–233.
- **Output path is a directory:** rejected even with `-y/--overwrite`, and rejected again in the muxer. **Code:** `src/cli.cpp`, `src/muxer.cpp`.
- **Input and output are the same file:** rejected using canonicalized paths (case-insensitive on Windows). **Code:** `src/cli.cpp` (`canonicalKey`).
- **Unknown option or duplicate `-i`/`-o`:** exit `2`. **Code:** `src/cli.cpp`.
- **Help/version with otherwise invalid options:** help/version short-circuit only after the parse loop; an unknown option or bad inline value encountered during the loop still fails. **Code:** `src/cli.cpp`.
- **`--audio-mode copy` on unknown query result:** treated as supported and passed to muxer. **Code + Measured.**
- **Output container with no single-file output (`AVFMT_NOFILE`):** rejected by muxer. **Code:** `src/muxer.cpp` lines 131–134.
- **Invalid chapters:** chapters with negative start or non-positive duration are skipped; valid ones copied. **Code:** `src/muxer.cpp` lines 219–249.
- **Unicode paths:** Windows uses UTF-16 command-line collection converted to UTF-8 for FFmpeg and filesystem operations. **Code + Measured.**
- **Progress final line:** forced to `100.0%` even if the estimated duration/frame count was slightly off. **Code:** `src/progress.cpp`.
- **POSIX code paths:** `#else` branches exist for argument collection and non-Windows rename fallback, but the shipped artifact and all verification are Windows x64 only; POSIX behavior is unverified. **Code + Gap.**

### 7.3 Repository, packaging, and verification gaps

- **No automated tests, test harness, CI workflow, scripts, or benchmarks checked into the repository.** All verification was manual. **Gap.**
- **No README or product documentation existed before this dossier.** **Gap.**
- **No installer, GUI, portable launcher, config file, or log-file option.** **Gap.**
- **No Windows file-version resource** in `video_upscaler.exe`; version is available through `--version`. **Measured.**
- **Not a Git repository**; changes are direct filesystem edits with no commit history. **Measured.**
- **`src/cli.cpp` compile-time fallback version is `1.0.0`** if `VIDEO_UPSCALER_VERSION` is undefined; CMake release builds define `1.1.0`. A non-CMake build that omits the define would report `1.0.0`. **Code.**
- **Release archive omits license/attribution files:** it contains only `video_upscaler.exe` and seven FFmpeg DLLs; the bundled FFmpeg package is GPLv3-enabled and includes `LICENSE.txt` at `tools/ffmpeg/ffmpeg-n8.1-latest-win64-gpl-shared-8.1/LICENSE.txt`, but the archive does not ship it. This is a packaging/compliance gap, not legal advice. **Gap.**
- **Unused packaged DLLs:** `avdevice-62.dll` and `avfilter-11.dll` are copied/packaged by the `*.dll` glob but are not imported by the executable. **Code + Measured.**
- **Benchmark scope:** measured on one laptop with thermal throttling; one full-movie run was not performed; no quality metric was measured; `--fast` does not guarantee a wall-clock speedup. **Measured + Gap.**
- **Portfolio media gap:** no real screenshots, logo, product poster, or benchmark chart files exist yet; the suggested Next.js tree marks such files as planned placeholders. **Gap.**

---

## 8. Portfolio assets

### 8.1 Tagline and summary

- **Tagline (7 words):** *Native FFmpeg upscaling to 4K and 8K.*
- **Short card summary:** A native C++20/FFmpeg CLI that upscales 360p movies to 4K/8K with hardware-first encoding, automatic CPU fallback, audio/subtitle handling, atomic output, and honest benchmarks.
- **Long summary:** `video_upscaler` is a Windows command-line tool built directly on FFmpeg's C libraries. It plans resolution and container output, probes NVENC/QSV/AMF/CPU encoders, scales video with Lanczos filtering, handles audio copy or AAC fallback, stream-copies supported subtitles, and writes atomically to a same-directory temp file before replacing the destination. Version `1.1.0` adds `--fast` (CRF `20`, preset `veryfast`, explicit flags still win), with measured benchmarks and documented limitations.

### 8.2 Resume bullets (4)

- Built a native C++20 FFmpeg CLI that upscales 360p video to 4K/8K with hardware-first encoder probing (NVENC, QSV, AMF), automatic CPU fallback, and zero subprocess or shell calls.
- Engineered a packet-oriented media pipeline with Lanczos scaling, audio stream-copy/AAC fallback, subtitle copy/skip, faststart muxing, and interrupt-safe atomic output replacement.
- Added a `--fast` preset (CRF 20, `veryfast`, explicit flags still win) that reduced a 2-minute 4K output by 19.07% (168.5 → 136.3 MiB), with honest thermal-variance bounds of 54.7–88.2s across non-outlier runs.
- Benchmarked QSV vs CPU on a real 360p→4K clip, measuring 6.97× speedup at defaults and 2.36× with `--fast` on a 30-second sample, and documented 8K fallback and packaging gaps.

### 8.3 Architecture diagram (Mermaid, copy-paste)

```mermaid
flowchart TD
    A["main.cpp<br/>UTF-16 args, console UTF-8, signal handlers,<br/>exception-to-exit-code mapping"] --> B["cli.cpp<br/>parse args, apply --fast defaults,<br/>positionals, validate options"]
    B --> C["pipeline.cpp<br/>runPipeline: plan, probe, encode, mux"]
    C --> D["input_media.cpp<br/>open demuxer, select video stream,<br/>read packet loop"]
    C --> E["resolution.cpp<br/>preset/custom dimension planning"]
    C --> F["audio_pipeline.cpp<br/>planAudioStreams + AudioPipeline"]
    C --> G["encoder.cpp<br/>candidate list, probe, open encoder"]
    C --> H["muxer.cpp<br/>container, temp file, faststart,<br/>metadata/chapters, atomic replace"]
    C --> I["video_pipeline.cpp<br/>decode -> libswscale Lanczos -> encode"]
    C --> J["progress.cpp<br/>stderr progress reporter"]
    D --> I
    D --> F
    D --> H
    G --> I
    I --> H
    F --> H
    C --> K["Subtitles<br/>stream-copy packets via Muxer"]
    K --> H
```

### 8.4 Suggested Next.js showcase file tree

```text
portfolio-web/
├─ app/
│  ├─ layout.tsx
│  ├─ page.tsx
│  ├─ globals.css
│  └─ case-studies/
│     └─ video-upscaler/
│        └─ page.tsx
├─ components/
│  ├─ case-study/
│  │  ├─ Hero.tsx
│  │  ├─ ArchitectureDiagram.tsx
│  │  ├─ CliReference.tsx
│  │  ├─ BenchmarkTable.tsx
│  │  ├─ VerificationChecklist.tsx
│  │  ├─ LimitationsPanel.tsx
│  │  └─ ResumeBullets.tsx
│  └─ ui/
│     ├─ Badge.tsx
│     ├─ Card.tsx
│     └─ Section.tsx
├─ content/
│  └─ project-dossier.json
├─ lib/
│  └─ dossier.ts
├─ public/
│  └─ projects/
│     └─ video-upscaler/
│        ├─ poster.png
│        ├─ architecture-flow.svg
│        ├─ benchmark-qsv-vs-cpu.svg
│        └─ cli-dry-run.png
├─ package.json
├─ tsconfig.json
├─ next.config.ts
└─ README.md
```

**Asset status and sanitized paths:**

| Asset | Suggested relative/public path | Status | Notes |
| --- | --- | --- | --- |
| Markdown dossier | `docs/PROJECT_DOSSIER.md` | Exists | Source of truth for this case study. |
| JSON dossier | `docs/project-dossier.json` | Exists | Companion data; copy to `content/project-dossier.json` for the Next.js app. |
| Next.js dossier copy | `content/project-dossier.json` | Planned | Keep the same schema; no local absolute paths or personal paths. |
| Architecture flow graphic | `public/projects/video-upscaler/architecture-flow.svg` | Planned | Optional static export of the Mermaid diagram; the diagram can also be rendered from text in `ArchitectureDiagram.tsx`. |
| Benchmark chart | `public/projects/video-upscaler/benchmark-qsv-vs-cpu.svg` | Planned | Build from §6.4 and §6.6 data; include variance/outlier labels. |
| CLI dry-run screenshot | `public/projects/video-upscaler/cli-dry-run.png` | Planned | Capture a real terminal run; sanitize user paths before publishing. |
| Poster / social card | `public/projects/video-upscaler/poster.png` | Planned | No product logo or screenshot exists yet. |
| Release download | External release URL (not committed under `public/`) | Planned | Link to the `video_upscaler_win64.7z` release; do not commit the 45 MB binary into the web repo. |

No real UI screenshots, logo, poster, or chart files exist yet; the `public/` paths above are planned portfolio placeholders. **Gap.** All paths in the JSON companion are relative and sanitized; benchmark source paths use `<bench>` placeholders rather than local user directories.

### 8.5 Suggested case-study page sections

1. **Hero:** product name, 7-word tagline, version `1.1.0`, release size, platform, and concise summary.
2. **Problem & constraints:** 360p→4K movie conversion, native FFmpeg only, no shell/subprocess, preserve existing features, honest benchmark reporting.
3. **Architecture:** Mermaid diagram, module table, encoder candidate/fallback flow, CRF and `--fast` semantics.
4. **CLI walkthrough:** 3–4 examples from §3.6 (default 4K, `--fast`, override dry-run, 8K fallback or audio/subtitle example).
5. **Benchmarks:** sustained 2-minute QSV table with variance/outlier callout, output verification table, 30-second QSV-vs-CPU table, and clearly separated full-movie estimates.
6. **Verification:** checklist and exact commands from §6.10, including the no-subprocess scan.
7. **Limitations & edge cases:** honest limitations from §7, including no hardware decode/scaling, audio copy query nuance, no tests/CI, and packaging/compliance gap.
8. **Takeaways / resume bullets:** the four bullets from §8.2.

### 8.6 JSON dossier schema (`docs/project-dossier.json`)

The JSON companion uses schema version `1.0.0` and mirrors the facts in this document. It is intentionally section-oriented for direct import into a Next.js server component or static data loader.

| Top-level key | Purpose |
| --- | --- |
| `schemaVersion`, `generatedAt`, `evidence` | Dossier version, evidence date, and evidence-label definitions. |
| `product` | Name, version, tagline, summary, feature list, non-goals, `--fast` semantics. |
| `architecture` | Mermaid diagram, module inventory, data flow, encoder selection/fallback, pixel formats, backend option mapping, CRF semantics, audio/subtitle/muxer/logging/cancellation behavior. |
| `cli` | Synopsis, parsing rules, complete option table, resolution rules, validation, exit codes, 8 real examples. |
| `media` | Input selection, output container behavior, format matrix. |
| `build` | Environment, commands, compiler/linker flags, CMake facts, FFmpeg package facts. |
| `release` | Artifacts, sizes, hashes, version text, PE imports, archive contents, compliance gap. |
| `benchmarks` | Environment, methodology, source/clips, sustained 2-minute runs and stats, output verification, 30-second QSV-vs-CPU comparison, additional tests, estimates, caveats. |
| `verification` | Functional checklist and reproducible commands. |
| `limitations`, `edgeCases`, `gaps` | Implementation limits, verified edge cases, and repository/packaging/verification gaps. |
| `portfolio` | Tagline, summary, resume bullets, Mermaid diagram, sanitized asset paths, Next.js file tree, case-study section outline. |
| `provenance` | Source file inventory, line counts, evidence boundaries, and explicit unverified/estimated items. |

**Conventions:** all evidence entries carry one of `code`, `measured`, `estimate`, or `gap`; all times are seconds unless a label says otherwise; all byte counts are raw bytes; MiB/GiB values are binary units; no local user paths or secrets are included in the JSON.

### 8.7 Evidence boundaries at a glance

| Claim type | Examples | How to treat in portfolio copy |
| --- | --- | --- |
| Verified code facts | Candidate order, `--fast` override rules, pixel-format lists, audio/subtitle planning, atomic temp-file replace, exit codes, 4,834 source/build lines. | State directly; cite source files. |
| Measured results | `1.1.0` version output, hashes, archive contents, QSV 2-minute runs, output sizes/bitrates, 30-second QSV-vs-CPU numbers, 8K fallback, Unicode/audio/subtitle tests, Ctrl+C exit `130`. | Present with machine context and variance caveats; do not generalize to all hardware. |
| Estimates | Full-movie runtime (~59–95 min `--fast` non-outlier range; ~1h19–1h22m default) and output size (~9.26 GB / ~11.45 GB). | Label as linear extrapolations, not measurements. |
| Gaps / unverified | No full-movie run, no automated tests/CI, no quality metric, no screenshots/logo, no POSIX verification, no license/README in archive, no Windows version resource. | Disclose explicitly or mark as planned work; do not imply they exist. |

---

*End of dossier. Companion JSON: [`docs/project-dossier.json`](project-dossier.json).*

