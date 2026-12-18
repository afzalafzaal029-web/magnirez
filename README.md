# Magnirez — Native C++20 / FFmpeg 4K & 8K Video Upscaler CLI

**Magnirez** is a native Windows x64 command-line video upscaler and converter built directly on FFmpeg's C libraries (`libavformat`, `libavcodec`, `libswscale`, `libswresample`, `libavutil`). It upscales video to 720p, 1080p, 2K, 4K, 8K, or custom dimensions with hardware-first encoder probing, automatic CPU fallback, audio/subtitle handling, and atomic output replacement — with **zero subprocess or shell calls**.

- **Showcase Website:** [https://magnirez.vercel.app](https://magnirez.vercel.app)
- **Author:** Afzaal Chandio — [portfolioafzaal.vercel.app](https://portfolioafzaal.vercel.app)
- **Version:** `v1.1.0` (Windows x64 Portable)
- **Web Repo:** [afzalafzaal029-web/magnirez-web](https://github.com/afzalafzaal029-web/magnirez-web)
- **Releases:** [afzalafzaal029-web/magnirez/releases](https://github.com/afzalafzaal029-web/magnirez/releases)

---

## Key Features

- **Native FFmpeg C API pipeline** — Links directly against `avformat`, `avcodec`, `swscale`, `swresample`, and `avutil`. No `ffmpeg.exe` or `ffprobe.exe` subprocess calls.
- **Hardware-first encoder probing** — Automatic candidate order: `NVENC` → `Intel Quick Sync (QSV)` → `AMD AMF` → `CPU (libx264 / libx265)`.
- **Automatic CPU fallback** — If hardware probing or initialization fails, Magnirez falls back to CPU encoding cleanly without aborting.
- **Resolution presets & custom dimensions** — Supports `720p`, `1080p`, `2K`, `4K`, `8K`, or custom `--width` / `--height` with aspect-preserving fit, `--keep-aspect`, or exact `--stretch`.
- **Lanczos scaling** — CPU decode + `libswscale` Lanczos conversion (`SWS_LANCZOS | SWS_ACCURATE_RND | SWS_BITEXACT`).
- **Audio handling** — Stream-copy when target container accepts the audio codec, otherwise automatic native FFmpeg `aac` transcode with `libswresample` + `AVAudioFifo` (supports 5.1 layouts and custom bitrates).
- **Subtitle handling** — Stream-copies supported subtitle streams; unsupported streams are skipped with a warning (`--no-subs` to silence).
- **Atomic output replacement** — Writes to a same-directory temporary file and atomically replaces the destination with `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
- **MP4/MOV `+faststart` by default** — Moves `moov` atom ahead of `mdat` for instant web playback.
- **`--fast` shortcut** — Applies `CRF 20` + `veryfast` defaults unless `--speed`, `--crf`, or `--encoder` are explicitly passed.
- **Unicode Windows paths** — Collects UTF-16 arguments via `CommandLineToArgvW` and converts to UTF-8 for FFmpeg and filesystem APIs.
- **Clean cancellation** — `Ctrl+C` / `SIGINT` sets an interrupt flag, removes temp files, and exits with code `130`.
- **Dry-run planning** — `--dry-run` validates input, encoder probing, and output plan without writing any file.

---

## v1.1.0 Packaging Note

> The executable inside the release archive is named `video_upscaler.exe` (internal engine name). This is a rebranded packaging release; the compiled binary and SHA-256 hashes are unchanged from the verified v1.1.0 build.

---

## Download & Integrity Verification

Download the portable archive from **[Releases](https://github.com/afzalafzaal029-web/magnirez/releases)**:

| Artifact | Size | SHA-256 |
| --- | ---: | --- |
| `magnirez_win64.7z` | 45,050,126 bytes | `DDEDCE16C01E6650638CA30706CF84DA2583D7AE7CBF900E0B2BB95D2431DA3E` |
| `video_upscaler.exe` (inside archive) | 3,402,453 bytes | `09829977C6E2C9A34A35B542052D549551337F6F94748D020A56F6AFD1D5D948` |

Verify the archive before extracting:

```powershell
Get-FileHash .\magnirez_win64.7z -Algorithm SHA256
```

Extract and run:

```powershell
7z x .\magnirez_win64.7z -o"magnirez_win64"
cd .\magnirez_win64
.\video_upscaler.exe --version
```

---

## CLI Reference (Summary)

```text
video_upscaler -i <input> -o <output> [options]
video_upscaler <input> <output> [options]
```

### Core Options

| Flag | Description | Default |
| --- | --- | --- |
| `-i, --input <file>` | Input media file | Required |
| `-o, --output <file>` | Output media file (must include container extension) | Required |
| `-p, --preset <name>` | `720p`, `1080p`, `2k`, `4k`, `8k` (plus aliases like `uhd`, `fhd`, `qhd`) | None |
| `--width <px>` / `--height <px>` | Custom dimensions (`2..16384`, even-rounded) | None |
| `--keep-aspect` / `--stretch` | Aspect-fit inside box vs force exact dimensions | Off |
| `-c, --codec <h264\|hevc>` | Output video codec (`h264`, `hevc`) | `h264` |
| `-e, --encoder <mode>` | `auto` (`gpu`), `cpu`, `nvenc`, `qsv` (`intel`), `amf` (`amd`) | `auto` |
| `--crf <0-51>` | Quality target (lower = higher quality) | `18` |
| `--speed <preset>` | `ultrafast` … `placebo` | `slow` |
| `--fast` | Shortcut: sets speed `veryfast` and CRF `20` if not explicitly provided | Off |
| `--threads <n>` | CPU encoder threads (`0` = auto) | `0` |
| `--audio-mode <mode>` | `auto`, `copy` (`remux`), `aac` (`transcode`) | `auto` |
| `--audio-bitrate <bits/s>` | AAC fallback bitrate (`8000..1024000`, supports `192k`, `1m`) | `192000` |
| `--no-audio` / `--no-subs` | Drop audio / subtitle streams | Off |
| `-y, --overwrite` | Overwrite existing output file | Off |
| `--no-faststart` | Disable `+faststart` on MOV/MP4-family containers | Off |
| `--dry-run` | Probe and print plan without writing output | Off |
| `-v, --verbose` / `-q, --quiet` | Debug logging vs silent mode | Off |
| `-h, --help` / `-V, --version` | Print help / version info and exit `0` | — |

### Usage Examples

```powershell
# 1. Default 4K H.264 upscale (hardware-first, CRF 18, slow)
.\video_upscaler.exe -i .\input.mp4 -o .\output_4k.mp4 --preset 4k

# 2. Fast mode (CRF 20, veryfast)
.\video_upscaler.exe -i .\input.mp4 -o .\output_4k_fast.mp4 --preset 4k --fast

# 3. Dry-run with explicit override
.\video_upscaler.exe -i .\input.mp4 -o .\out.mp4 --preset 4k --fast --speed slow --crf 18 --encoder cpu --dry-run

# 4. 4K HEVC on QSV
.\video_upscaler.exe -i .\sample.mp4 -o .\hevc_4k.mp4 --preset 4k --codec hevc --fast

# 5. Audio + subtitle handling
.\video_upscaler.exe -i .\input.mkv -o .\output_720p.mkv --preset 720p --audio-bitrate 384k --fast
```

---

## Version Info (Exact Output)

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

---

## Architecture Overview

```text
main.cpp → cli.cpp → pipeline.cpp
                         ├── input_media.cpp      (demux, video stream selection)
                         ├── resolution.cpp       (preset/custom dimension planning)
                         ├── encoder.cpp          (NVENC → QSV → AMF → CPU fallback)
                         ├── video_pipeline.cpp   (CPU decode → libswscale Lanczos → encode)
                         ├── audio_pipeline.cpp   (stream copy / AAC transcode / FIFO)
                         ├── muxer.cpp            (temp file, faststart, atomic replace)
                         └── progress.cpp         (stderr progress reporting)
```

- **Source layout:** `src/` (11 `.cpp` files, 3,839 lines), `include/resolution_converter/` (12 `.hpp` files, 762 lines), `CMakeLists.txt` (233 lines) — **4,834 combined audited lines**.
- **Zero subprocess proof:** No `system`, `popen`, `CreateProcess`, `ShellExecute`, or `spawn` calls; only `std::system_category()` in `src/muxer.cpp`.
- **Technical Dossier:** Full code-verified audit in [`docs/PROJECT_DOSSIER.md`](docs/PROJECT_DOSSIER.md).

---

## Build from Source (Windows x64)

**Toolchain used for verified v1.1.0:**
- OS: Windows 11 x64
- Compiler: GCC 16.2.0 (`w64devkit`)
- CMake: 4.4.4 / Ninja: 1.13.2
- FFmpeg: shared Win64 GPL build (`avformat`, `avcodec`, `swscale`, `swresample`, `avutil`)

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

Output binary and FFmpeg DLLs are placed in `exe/`, and portable archive in `release/`.

---

## Known Limitations (Honest Scope)

- Video decoding and scaling run on CPU (`libswscale` Lanczos); no GPU decode or GPU scaling path.
- No deinterlacing, frame-rate conversion, denoising, sharpening, or HDR/ICC side-data preservation on re-encoded video.
- Audio transcode path targets native FFmpeg `aac` only; `--audio-bitrate` applies only when transcoding.
- Subtitle streams are stream-copied only; unsupported subtitle codecs are skipped with a warning.
- Temp-file output requires free disk space for the full output while an overwritten destination still exists.
- No GUI, installer, or automated CI/test suite in v1.1.0.

---

## License & FFmpeg Attribution

Bundled FFmpeg shared libraries are **GPLv3-enabled**. Redistributions and forks must comply with FFmpeg's license terms and include FFmpeg's `LICENSE.txt` attribution from the bundled package.

© 2026 Afzaal Chandio. All rights reserved.
