# FotoFiltr AI v2.3 (`FotoFiltrAI.exe`)

🌐 **English** | [Čeština (CZ)](docs/README.cs.md) | [Español (ES)](docs/README.es.md) | [Русский (RU)](docs/README.ru.md) | [日本語 (JP)](docs/README.ja.md)

A modern, standalone Windows desktop application (single `.exe` with no Python or external DLL dependencies) for accurate photo & video filtering, sorting, deduplication, and series detection powered by **local AI** (LM Studio, Ollama, llama.cpp, vLLM, or any OpenAI-compatible vision endpoint).

## Key Features

- **EXIF Metadata Extraction (`WIC`)** — Extracts `SubSecTimeOriginal` (millisecond burst precision), `ExposureTime`, `FNumber`, `ISO`, `ExposureBiasValue` (EV), `FocalLength`, and `Flash` directly via Windows Imaging Component.
- **Exact Duplicates (`SHA-256`)** — Finds byte-identical photos/videos and moves duplicates safely to the Windows Recycle Bin after confirmation.
- **Similar Photos** — Combines **pHash (DCT 32×32) + dHash + inner-crop dHash + 4×4 color layout** with **FAST-9 + 256-bit BRIEF keypoint RANSAC** (so bursts with moved subjects on the same background stay grouped) and **Union-Find** transitive grouping, flat-image protection, and optional AI verification of borderline pairs.
- **Multi-Scale Blur & Motion-Blur Detection** — Modified Laplacian + Tenengrad (Sobel) at **two scales (960 px & 480 px)** + **Immerkaer noise estimation** + anisotropic structure tensor coherence (detects smeared grass / high-contrast motion blur while protecting razor-sharp blinds/architecture) + **EXIF slow-shutter soft prior** (`t > 1 / (focal * 1.5)` without flash widens AI verification).
- **Dual-Crop AI Blur Verification** — Sends **two images** to the local VLM for flagged/borderline photos: (1) the resized full photo and (2) a true **1:1 `512×512` sharpest-tile/subject crop** so small local models can judge eye, text, and texture sharpness accurately.
- **Exposure Analysis** — Full 256-bin luminance histogram + per-channel RGB clipping + high-key/low-key protection (snow, night, silhouettes) + optional AI verification.
- **Pick Best Shot** — Groups burst sequences, scores local sharpness/exposure/dynamic range, and optionally runs a **multi-image AI jury (2–6 photos at once)** to choose the best shot (open eyes, crisp subject, natural expression).
- **AI Classification (`Text + Topic`)** — Pure English JSON prompts for maximum local model accuracy with `<think>...</think>` stripping, confidence score (`0–100%`), customizable categories, and safe routing of low-confidence results to `_Ke_Kontrole` / `_Review`.
- **Custom AI Filter** — Filter photos using any natural-language condition (e.g. *"photos with a dog or cat"*, *"receipts"*, *"closed eyes"*).
- **Series Detection (`Macro Focus Stack` / `Panorama` / `HDR`)**
  - **Macro Focus Stack:** Two-stage burst detection using **sub-second EXIF timestamps** anchored to **both** the previous frame and the cluster start frame. Requires at least 6 shots, tight near-identical framing (small shift `<= 3/64`, high NCC, matching aspect & brightness, anti-panorama pan guard), and verifies across the **entire burst cluster** that focus genuinely shifts across at least 2 distinct planes.
  - **Panorama:** Requires ≥ 3 sharp overlapping frames verified by **keypoint translation RANSAC** moving consistently in **one axis and direction** (rejects random 2-shot coincidences and direction reversals).
  - **HDR Bracketing:** EXIF-aware validation — when `ExposureBiasValue` or `ExposureTime` is present, requires real exposure stepping (`EV diff >= 0.6` or shutter ratio `>= 1.8×`) at matching focal length & aperture; falls back to strict luminance spread (`>= 32`, step `>= 14`) only when EXIF is missing.
- **Safety, Language & Reporting**
  - **UI Language Toggle (`CZ / EN`)** — Switches UI labels, output folder names, and HTML/CSV report headers between Czech and English (persisted as `Language` in `FotoFiltrAI.ini`).
  - **Toggleable Reports (`GenerateReports`)** — Checkbox to enable/disable HTML gallery and CSV report generation (persisted as `GenerateReports` in `FotoFiltrAI.ini`).
  - **Dry-Run Mode** (preview only, nothing moved)
  - **`_Ke_Kontrole` / `_Review` Folder** for low-confidence AI decisions
  - **Undo Last Session** via `_FotoFiltr_log.jsonl`
  - **Dark-mode Interactive HTML Gallery** (`_FotoFiltr_galerie_*.html` / `_FotoFiltr_gallery_*.html`) with thumbnails, status filters, and live search
  - **Excel-friendly UTF-8 CSV Report** (`_FotoFiltr_report_*.csv`)

## Quick Start

1. Start a local AI server (**LM Studio** → Developer → Start Server, **Ollama**, or **llama.cpp**).
2. Recommended local vision models for **16 GB VRAM / 32 GB RAM**:
   - **Gemma 4 12B** (`~8 GB`, best overall balance & fast structured JSON)
   - **Gemma 4 26B A4B (QAT Q4)** (`~14.2 GB`, highest quality MoE that fits 16 GB VRAM)
   - **Qwen3.5 9B** (`~7 GB`, excellent OCR for receipts/documents & multilingual text)
   - **Qwen3-VL 8B** (`~6–8 GB`, strong dedicated vision model)
3. Open `FotoFiltrAI.exe`, pick a server preset (`LM Studio`, `Ollama`, `llama.cpp`, or custom URL), click **`Načíst modely`** (Load Models), then **`Test AI`**.
4. Select or drag & drop a photo folder into the window.
5. Keep **`Zkušební režim` (Dry-Run)** checked for your first test — when finished, the HTML gallery opens automatically so you can inspect every decision, score, and AI reason.

## Output Folders (CZ / EN)

- `_Podobne\skupina_0001\...` / `_Similar\group_0001\...` — grouped similar photos
- `_Rozmazane\rozmazane` / `_Rozmazane\pohybove` (EN: `_Blurry\blurry` / `_Blurry\motion`) — blurry / motion-blurred photos
- `_Expozice\preexponovane` / `_Expozice\podexponovane` (EN: `_Exposure\overexposed` / `_Exposure\underexposed`) — overexposed / underexposed photos
- `_Horsi\<best_filename>\` / `_Worse\<best_filename>\` — rejected shots from burst series
- `_Roztridene\s_textem\<category>` / `_Roztridene\bez_textu\<category>` (EN: `_Sorted\with_text\<category>` / `_Sorted\no_text\<category>`) — classified by readable text & topic
- `_Filtr_AI\vyhovuje` / `_AI_Filter\matched` — photos matching your custom AI prompt
- `_Serie\macro_xxxx`, `_Serie\panorama_xxxx`, `_Serie\hdr_xxxx` (EN: `_Series\...`) — detected series
- `_Ke_Kontrole\...` / `_Review\...` — uncertain results (below minimum AI confidence) for quick manual review

## Settings (`FotoFiltrAI.ini`)

All UI settings are automatically saved beside `FotoFiltrAI.exe`, including:
- `Language` (`0` = CZ, `1` = EN)
- `GenerateReports` (`1` = write HTML/CSV reports, `0` = skip report generation)

## Build from Source

On Linux with `mingw-w64`:
```bash
# Run core unit tests
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core && ./tests/test_core

# Cross-compile standalone Windows x64 executable
./build.sh
```

On Windows with [MSYS2](https://www.msys2.org/) (**MinGW64** shell):
```bash
# Install compiler toolchain
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils

# Run core unit tests
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core.exe && ./tests/test_core.exe

# Build standalone Windows x64 executable
mkdir -p build
windres src/app.rc -O coff -o build/app_res.o
g++ -std=c++17 -O2 -Wall -Wextra -D_WIN32_WINNT=0x0A00 \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp \
  src/win_imaging.cpp src/win_http.cpp src/win_fileops.cpp \
  src/workflows.cpp src/main.cpp build/app_res.o \
  -o build/FotoFiltrAI.exe \
  -mwindows -municode -static -static-libgcc -static-libstdc++ -s \
  -luser32 -lgdi32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luuid \
  -lwindowscodecs -lwinhttp -lbcrypt -lpropsys -lshlwapi
```
