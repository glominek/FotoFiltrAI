# FotoFiltr AI v2.1 (`FotoFiltrAI.exe`)

🌐 **English** | [Čeština (CZ)](docs/README.cs.md) | [Español (ES)](docs/README.es.md) | [Русский (RU)](docs/README.ru.md) | [日本語 (JP)](docs/README.ja.md)

A modern, standalone Windows desktop application (single `.exe` with no Python or external DLL dependencies) for accurate photo & video filtering, sorting, deduplication, and series detection powered by **local AI** (LM Studio, Ollama, llama.cpp, vLLM, or any OpenAI-compatible vision endpoint).

## Key Features

- **Exact Duplicates (`SHA-256`)** — Finds byte-identical photos/videos and moves duplicates safely to the Windows Recycle Bin after confirmation.
- **Similar Photos** — Combines **pHash (DCT 32×32) + dHash + inner-crop dHash + 4×4 color layout** with **Union-Find** transitive grouping, flat-image protection, and optional AI verification of borderline pairs.
- **Blur & Motion-Blur Detection** — Modified Laplacian + Tenengrad (Sobel) + **Immerkaer noise estimation** with center-weighted 92nd percentile (protects bokeh portraits) and directional coherence analysis + optional AI confirmation.
- **Exposure Analysis** — Full 256-bin luminance histogram + per-channel RGB clipping + high-key/low-key protection (snow, night, silhouettes) + optional AI verification.
- **Pick Best Shot** — Groups burst sequences, scores local sharpness/exposure/dynamic range, and optionally runs a **multi-image AI jury (2–6 photos at once)** to choose the best shot (open eyes, crisp subject, natural expression).
- **AI Classification (`Text + Topic`)** — Structured JSON replies with `<think>...</think>` stripping, confidence score (`0–100%`), customizable categories, and safe routing of low-confidence results to `_Ke_Kontrole`.
- **Custom AI Filter** — Filter photos using any natural-language condition (e.g. *"photos with a dog or cat"*, *"receipts"*, *"closed eyes"*).
- **Series Detection (`Macro Focus Stack` / `Panorama` / `HDR`)**
  - **Macro Focus Stack (improved in v2.1):** Two-stage burst detection anchored to **both** the previous frame and the cluster start frame. Requires tight, nearly identical framing (small shift `<= 3/64`, high NCC, matching aspect & brightness, anti-panorama pan guard) and verifies across the **entire burst cluster** that focus genuinely shifts across at least 2 different planes. Rejects panoramas, moving subjects, and globally blurred duplicates while keeping complete focus-stack bursts together.
  - **Panorama:** Detects overlapping horizontal/vertical panning sequences (excluding blurry shots).
  - **HDR Bracketing:** Groups `Auto` or `3 / 5 / 7` exposure-bracketed shots with distinct brightness steps.
- **Safety & Reporting**
  - **Dry-Run Mode** (preview only, nothing moved)
  - **`_Ke_Kontrole` Review Folder** for low-confidence AI decisions
  - **Undo Last Session** via `_FotoFiltr_log.jsonl`
  - **Dark-mode Interactive HTML Gallery** (`_FotoFiltr_galerie.html`) with thumbnails, status filters, and live search
  - **Excel-friendly UTF-8 CSV Report** (`_FotoFiltr_report.csv`)

## Quick Start

1. Start a local AI server (**LM Studio** → Developer → Start Server, **Ollama**, or **llama.cpp**).
2. Recommended local vision models for **16 GB VRAM / 32 GB RAM**:
   - **Gemma 4 12B** (`~8 GB`, best overall balance & fast structured JSON)
   - **Gemma 4 26B A4B (QAT Q4)** (`~14.2 GB`, highest quality MoE that fits 16 GB VRAM)
   - **Qwen3.5 9B** (`~7 GB`, excellent OCR for receipts/documents & multilingual text)
   - **Qwen3-VL 8B** (`~6–8 GB`, strong dedicated vision model)
3. Open `FotoFiltrAI.exe`, pick a server preset (`LM Studio`, `Ollama`, `llama.cpp`, or custom URL), click **`Načíst modely`** (Load Models), then **`Test AI`**.
4. Select or drag & drop a photo folder into the window.
5. Keep **`Zkušební režim` (Dry-Run)** checked for your first test — when finished, `_FotoFiltr_galerie.html` opens automatically so you can inspect every decision, score, and AI reason.

## Output Folders

- `_Podobne\skupina_0001\...` — grouped similar photos
- `_Rozmazane\rozmazane` / `_Rozmazane\pohybove` — blurry / motion-blurred photos
- `_Expozice\preexponovane` / `_Expozice\podexponovane` — overexposed / underexposed photos
- `_Horsi\<best_filename>\` — rejected shots from burst series
- `_Roztridene\s_textem\<category>` / `_Roztridene\bez_textu\<category>` — classified by readable text & topic
- `_Filtr_AI\vyhovuje` — photos matching your custom AI prompt
- `_Serie\macro_xxxx`, `_Serie\panorama_xxxx`, `_Serie\hdr_xxxx` — detected series
- `_Ke_Kontrole\...` — uncertain results (below minimum AI confidence) for quick manual review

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
