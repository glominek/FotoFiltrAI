# FotoFiltr AI v2.3 (`FotoFiltrAI.exe`)

🌐 [English](../README.md) | [Čeština (CZ)](README.cs.md) | **Español (ES)** | [Русский (RU)](README.ru.md) | [日本語 (JP)](README.ja.md)

Aplicación moderna e independiente para Windows (un solo archivo `.exe`, sin Python ni DLL externas) para filtrar, clasificar, deduplicar y agrupar fotos y vídeos mediante **IA local** (LM Studio, Ollama, llama.cpp, vLLM o cualquier servidor compatible con OpenAI).

## Características principales

- **Duplicados exactos (`SHA-256`)** — Encuentra archivos idénticos byte a byte y los envía de forma segura a la Papelera tras confirmación.
- **Fotos similares** — Combina **pHash (DCT 32×32) + dHash + dHash de recorte central + mapa de color 4×4** con **Union-Find**, protección ante superficies lisas y verificación opcional con IA.
- **Detección de desenfoque y trepidación** — Laplaciano modificado + Tenengrad (Sobel) + **estimación de ruido Immerkaer**, percentil 92 ponderado al centro (protege retratos con bokeh) y coherencia direccional + verificación opcional con IA.
- **Análisis de exposición** — Histograma de 256 niveles + recorte RGB por canal + protección high-key/low-key (nieve, noche, siluetas) + verificación opcional con IA.
- **Elegir la mejor foto** — Agrupa ráfagas, puntúa nitidez/exposición/rango dinámico y opcionalmente usa un **jurado de IA multiimagen (2–6 fotos a la vez)** para elegir la mejor (ojos abiertos, sujeto nítido, expresión natural).
- **Clasificación IA (`Texto + Tema`)** — Respuestas JSON estructuradas con eliminación de bloques `<think>...</think>`, porcentaje de confianza (`0–100 %`), categorías editables y envío seguro de resultados dudosos a `_Review`.
- **Filtro IA personalizado** — Busca fotos según cualquier descripción (p. ej. *"fotos con un perro o gato"*, *"recibos"*).
- **Detección de series (`Macro Focus Stack` / `Panorama` / `HDR`)**
  - **Macro Focus Stack (mejorado en v2.1):** Detección en dos fases anclada tanto al fotograma anterior como al inicial. Exige encuadre casi idéntico (desplazamiento `<= 3/64`, alta correlación NCC, mismo brillo y proporción, protección antipanorama) y verifica en **todo el grupo** que el enfoque cambie realmente entre al menos 2 planos. Rechaza panorámicas, objetos en movimiento y duplicados borrosos sin dividir la ráfaga.
  - **Panorama:** Detecta secuencias panorámicas horizontales o verticales superpuestas.
  - **HDR:** Agrupa `Auto` o `3 / 5 / 7` fotos con horquillado de exposición.
- **Seguridad, idiomas e informes** — La interfaz y las carpetas de salida están disponibles en checo, inglés, español, ruso y japonés (inglés predeterminado); **modo de prueba (Dry-Run)**, carpeta de revisión, función **Deshacer (Undo)** basada en `_FotoFiltr_log.jsonl`, **galería HTML oscura** (`_FotoFiltr_gallery_*.html`) y **reporte CSV** (`_FotoFiltr_report_*.csv`).

## Inicio rápido

1. Inicia tu servidor local de IA (**LM Studio**, **Ollama** o **llama.cpp**).
2. Modelos de visión recomendados para **16 GB VRAM / 32 GB RAM**:
   - **Gemma 4 12B** (`~8 GB`, mejor equilibrio velocidad/precisión)
   - **Gemma 4 26B A4B (QAT Q4)** (`~14,2 GB`, máxima calidad MoE en 16 GB VRAM)
   - **Qwen3.5 9B** (`~7 GB`, excelente OCR para recibos y documentos)
   - **Qwen3-VL 8B** (`~6–8 GB`, muy fiable para visión general)
3. Abre `FotoFiltrAI.exe`, selecciona tu servidor, pulsa **`Load Models`** y después **`Test AI`**.
4. Arrastra tu carpeta de fotos a la ventana.
5. Activa **`Dry-Run`** para la primera prueba y revisa `_FotoFiltr_gallery_*.html`.

## Carpetas de salida

- `_Similares\grupo_0001\...` — fotos similares agrupadas
- `_Desenfocadas\desenfocadas` / `_Desenfocadas\movimiento` — fotos desenfocadas o movidas
- `_Exposicion\sobreexpuestas` / `_Exposicion\subexpuestas` — fotos sobreexpuestas o subexpuestas
- `_Peores\<nombre_de_la_mejor>\` — fotos descartadas de una ráfaga
- `_Clasificadas\con_texto\<categoria>` / `_Clasificadas\sin_texto\<categoria>` — fotos clasificadas por texto y tema
- `_Filtro_IA\coinciden` — fotos que coinciden con el filtro personalizado
- `_Series\macro_xxxx`, `_Series\panoramica_xxxx`, `_Series\hdr_xxxx` — series detectadas
- `_Revision\...` — resultados inciertos que requieren revisión manual

El idioma se cambia desde la aplicación y se guarda en `FotoFiltrAI.ini`: `Language` (`0` = checo, `1` = inglés, valor predeterminado, `2` = español, `3` = ruso, `4` = japonés).

## Compilar desde el código fuente

En Linux con `mingw-w64`:
```bash
# Ejecutar pruebas unitarias del núcleo
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core && ./tests/test_core

# Compilación cruzada del ejecutable independiente de Windows x64
./build.sh
```

En Windows con [MSYS2](https://www.msys2.org/) (consola **MinGW64**):
```bash
# Instalar herramientas de compilación
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils

# Ejecutar pruebas unitarias del núcleo
g++ -std=c++17 -O2 -Wall -Wextra \
  src/core_json.cpp src/core_vision.cpp src/core_ai_prompts.cpp tests/test_core.cpp \
  -o tests/test_core.exe && ./tests/test_core.exe

# Compilar el ejecutable independiente de Windows x64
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
