# FotoFiltr AI v2.3 (`FotoFiltrAI.exe`)

🌐 [English](../README.md) | **Čeština (CZ)** | [Español (ES)](README.es.md) | [Русский (RU)](README.ru.md) | [日本語 (JP)](README.ja.md)

Moderní, samostatná Windows aplikace (jeden `.exe` soubor bez nutnosti instalace Pythonu nebo jakýchkoliv DLL) pro přesné filtrování, třídění a čištění fotek a videí ve spolupráci s **lokální AI** (LM Studio, Ollama, llama.cpp, vLLM nebo jakýkoliv OpenAI-kompatibilní server).

## Hlavní funkce

- **Přesné duplikáty (`SHA-256`)** — najde bitově shodné fotky/videa a po potvrzení je bezpečně přesune do koše.
- **Podobné fotky** — kombinace **pHash (DCT 32×32) + dHash + dHash vnitřního výřezu + 4×4 barevná mapa** + **Union-Find** + ochrana proti jednolitým plochám + volitelné AI ověření hraničních dvojic.
- **Detekce rozmazání a pohybové neostrosti** — modifikovaný Laplacián + Tenengrad (Sobel) + **Immerkaer odhad šumu**, 92. percentil s váhou na střed obrazu (chrání portréty s bokehem) a analýza směrové koherence + volitelné AI ověření.
- **Expozice** — 256-stupňový histogram + per-channel RGB clipping + ochrana high-key/low-key snímků (sníh, noc, silueta) + volitelné AI ověření.
- **Vybrat nejlepší** — seskupí sérii snímků, ohodnotí ostrost/expozici/DR a volitelně použije **AI porotu (2–6 fotek najednou)** (otevřené oči, ostrý subjekt, přirozený výraz).
- **Třídění (`text + téma`)** — strukturované JSON odpovědi, odstranění `<think>...</think>`, jistota (`0–100 %`), upravitelné kategorie a bezpečné přesměrování nejistých výsledků do `_Ke_Kontrole`.
- **Vlastní AI filtr** — najde fotky podle libovolného českého popisu (např. *„fotky, kde je pes nebo kočka“*, *„účtenky“*).
- **Detekce sérií (`Makro focus-stack` / `Panorama` / `HDR`)**
  - **Makro série (vylepšeno ve v2.1):** Dvoufázová detekce burst sérií ukotvená k **předchozímu i prvnímu snímku série**. Vyžaduje téměř totožný záběr (malý posun `<= 3/64`, vysokou NCC shodu, shodný poměr stran a jas, ochranu proti panoramatům) a kontroluje **napříč celou sérií**, zda se zaostření skutečně posunulo alespoň mezi 2 různými rovinami. Odmítne panoramata hor, pohybující se objekty i globálně rozmazané duplikáty a udrží celou focus-stack sérii pohromadě.
  - **Panorama:** Detekuje překrývající se horizontální/vertikální série (bez rozmazaných snímků).
  - **HDR bracketing:** Seskupí `Auto` nebo `3 / 5 / 7` snímků s odlišným jasem.
- **Bezpečnost, jazyky a reporty** — UI a výstupní složky jsou dostupné v češtině, angličtině, španělštině, ruštině a japonštině (výchozí jazyk je angličtina); **Zkušební režim (Dry-Run)**, složka **`_Ke_Kontrole`**, tlačítko **`Vrátit přesuny (Undo)`** podle `_FotoFiltr_log.jsonl`, **tmavá HTML vizuální galerie** (`_FotoFiltr_galerie.html`) a **CSV report** (`_FotoFiltr_report.csv`).

## Rychlý start

1. Spusť lokální AI server (**LM Studio** → Developer → Start Server, **Ollama**, nebo **llama.cpp**).
2. Doporučené vision modely pro **16 GB VRAM / 32 GB RAM**:
   - **Gemma 4 12B** (`~8 GB`, nejlepší poměr přesnost/rychlost, spolehlivý JSON)
   - **Gemma 4 26B A4B (QAT Q4)** (`~14,2 GB`, nejvyšší kvalita MoE na 16 GB VRAM)
   - **Qwen3.5 9B** (`~7 GB`, výborný na OCR účtenek/dokumentů a češtinu)
   - **Qwen3-VL 8B** (`~6–8 GB`, silný specializovaný vision model)
3. Otevři `FotoFiltrAI.exe`, vyber preset serveru, klikni **`Načíst modely`** a pak **`Test AI`**.
4. Vyber nebo přetáhni složku s fotkami do okna.
5. Pro první test nech zaškrtnutý **`Zkušební režim`** — po dokončení se otevře HTML galerie `_FotoFiltr_galerie.html` s náhledem každé fotky, skóre i důvodem.

## Výstupní složky

- `_Podobne\skupina_0001\...` — seskupené podobné fotky / duplicity
- `_Rozmazane\rozmazane` a `_Rozmazane\pohybove` — rozmazané fotky
- `_Expozice\preexponovane` a `_Expozice\podexponovane` — zkažená expozice
- `_Horsi\<nazev_nejlepsi>\` — horší snímky z vybrané série
- `_Roztridene\s_textem\<kategorie>` a `_Roztridene\bez_textu\<kategorie>` — roztříděné podle textu a tématu
- `_Filtr_AI\vyhovuje` — fotky odpovídající tvému vlastnímu popisu
- `_Serie\makro_xxxx`, `_Serie\panorama_xxxx`, `_Serie\hdr_xxxx` — detekované série
- `_Ke_Kontrole\...` — nejisté případy (jistota AI < nastavené minimum) pro rychlou ruční kontrolu

## Nastavení (`FotoFiltrAI.ini`)

Jazyk UI lze kdykoliv změnit v aplikaci. Hodnoty `Language`: `0` = čeština, `1` = angličtina (výchozí), `2` = španělština, `3` = ruština, `4` = japonština.

## Kompilace ze zdrojového kódu

Z Linuxu pomocí `mingw-w64`:
```bash
# Spuštění jednotkových testů jádra
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core && ./tests/test_core

# Křížová kompilace samostatného Windows x64 souboru .exe
./build.sh
```

Ve Windows pomocí [MSYS2](https://www.msys2.org/) (shell **MinGW64**):
```bash
# Instalace překladače
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils

# Spuštění jednotkových testů jádra
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core.exe && ./tests/test_core.exe

# Sestavení samostatného Windows x64 souboru .exe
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
