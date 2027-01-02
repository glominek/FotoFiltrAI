# FotoFiltr AI v2.3 (`FotoFiltrAI.exe`)

🌐 [English](../README.md) | [Čeština (CZ)](README.cs.md) | [Español (ES)](README.es.md) | [Русский (RU)](README.ru.md) | **日本語 (JP)**

**ローカル AI**（LM Studio、Ollama、llama.cpp、vLLM、または OpenAI 互換のビジョンサーバー）と連携して、写真・動画を高精度にフィルタリング、分類、重複削除、シリーズ検出できる Windows 用単体アプリ（Python や外部 DLL 不要の `.exe` 1 ファイル）です。

## 主な機能

- **完全一致の重複削除 (`SHA-256`)** — バイナリ一致するファイルを検出し、確認後に安全にゴミ箱へ移動します。
- **類似写真のグループ化** — **pHash (DCT 32×32) + dHash + 中央クロップ dHash + 4×4 カラーマップ** と **Union-Find** を組み合わせ、単色画像の誤検出を防止し、境界ペアには任意の AI 確認も実行できます。
- **ピンボケ・手ブレ検出** — 修正ラプラシアン + Tenengrad (Sobel) + **Immerkaer ノイズ推定**、中央重視の 92 パーセンタイル（ボケ味のあるポートレートを保護）、方向コヒーレンス解析 + 任意の AI 確認。
- **露出チェック** — 256 階調ヒストグラム + RGB チャンネル別クリッピング + ハイキー／ローキー保護（雪景色、夜景、シルエット）+ 任意の AI 確認。
- **ベストショット選択** — 連写グループを自動検出し、シャープネス・露出・ダイナミックレンジを評価。任意の **AI 審査（2〜6 枚同時比較）** で目が開いた鮮明な 1 枚を選べます。
- **AI 自動分類 (`テキスト有無 + テーマ`)** — `<think>...</think>` 除去対応の JSON パーサー、信頼度（`0–100%`）、カスタムカテゴリ、低信頼度画像の `_Review` 安全振り分け。
- **カスタム AI フィルター** — 自然言語の条件で写真を抽出できます（例：「犬や猫が写っている写真」「レシート」など）。
- **シリーズ検出 (`マクロ フォーカススタック` / `パノラマ` / `HDR`)**
  - **マクロ フォーカススタック（v2.1 で大幅改善）:** 直前のフレームとシリーズ先頭フレームの**両方**を基準にした 2 段階クラスタリング。ほぼ完全一致の構図（ズレ `<= 3/64`、高 NCC、近い明るさ・アスペクト比、パノラマ誤認防止ガード）を必須とし、**グループ全体**で少なくとも 2 つの異なるピント面が存在することを確認します。山のパノラマや動く被写体、全体ブレの重複を除外しつつ、連写スタックを漏れなくまとめます。
  - **パノラマ:** 水平・垂直方向に重なる連続写真を検出（ピンボケ画像は除外）。
  - **HDR ブラケット:** 明るさが段階的に異なる `Auto` または `3 / 5 / 7` 枚の連写をグループ化。
- **安全性、言語、レポート** — UI と出力フォルダーはチェコ語、英語、スペイン語、ロシア語、日本語に対応（既定は英語）。**ドライラン（試験実行）**、確認フォルダー、`_FotoFiltr_log.jsonl` による **元に戻す (Undo)**、サムネイル・フィルター・検索付きの **ダークモード HTML ギャラリー**（`_FotoFiltr_gallery_*.html`）、Excel 対応 **UTF-8 CSV レポート**（`_FotoFiltr_report_*.csv`）。

## クイックスタート

1. ローカル AI サーバー（**LM Studio**、**Ollama**、または **llama.cpp**）を起動します。
2. **VRAM 16 GB / RAM 32 GB** 向けのおすすめビジョンモデル：
   - **Gemma 4 12B**（`~8 GB`、速度と精度のバランスが最良）
   - **Gemma 4 26B A4B (QAT Q4)**（`~14.2 GB`、16 GB VRAM で最高品質の MoE）
   - **Qwen3.5 9B**（`~7 GB`、レシート・文書の OCR や多言語に強い）
   - **Qwen3-VL 8B**（`~6–8 GB`、安定したビジョン専用モデル）
3. `FotoFiltrAI.exe` を開き、サーバープリセットを選んで **`Load Models`** → **`Test AI`** をクリックします。
4. 写真フォルダを選択（またはドラッグ＆ドロップ）します。
5. 初回は **`Dry-Run`** にチェックを入れたまま実行し、自動表示される `_FotoFiltr_gallery_*.html` で結果を確認してください。

## 出力フォルダー

- `_類似写真\グループ_0001\...` — 類似写真のグループ
- `_ぼけ写真\ピンぼけ` / `_ぼけ写真\手ブレ` — ピンぼけ・手ブレ写真
- `_露出\露出過多` / `_露出\露出不足` — 露出オーバー・アンダー
- `_低評価\<ベスト写真のファイル名>\` — 連写から選外になった写真
- `_分類済み\テキストあり\<カテゴリ>` / `_分類済み\テキストなし\<カテゴリ>` — テキストとテーマによる分類
- `_AIフィルター\一致` — カスタム AI 条件に一致した写真
- `_シリーズ\マクロ_xxxx`、`_シリーズ\パノラマ_xxxx`、`_シリーズ\hdr_xxxx` — 検出したシリーズ
- `_要確認\...` — 手動確認が必要な不確かな結果

言語はアプリ内で変更でき、`FotoFiltrAI.ini` に保存されます。`Language` は `0` = チェコ語、`1` = 英語（既定）、`2` = スペイン語、`3` = ロシア語、`4` = 日本語です。

## ソースからのビルド

Linux（`mingw-w64`）環境:
```bash
# コア単体テストを実行
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core && ./tests/test_core

# Windows x64 スタンドアロン実行ファイルをクロスコンパイル
./build.sh
```

Windows（[MSYS2](https://www.msys2.org/) の **MinGW64** シェル）環境:
```bash
# コンパイラツールチェーンをインストール
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils

# コア単体テストを実行
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core.exe && ./tests/test_core.exe

# Windows x64 スタンドアロン実行ファイルをビルド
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
