# FotoFiltr AI v2.0 (`FotoFiltrAI.exe`)

Moderní, samostatná Windows aplikace (jeden `.exe` soubor bez nutnosti instalace Pythonu nebo jakýchkoliv DLL) pro přesné filtrování, třídění a čištění fotek a videí ve spolupráci s **lokální AI** (LM Studio, Ollama, llama.cpp, vLLM nebo jakýkoliv OpenAI-kompatibilní server).

## Proč původní `SmazDuplikaty.c` nebyl přesný (hlavní opravy)

1. **Rozbité parsování odpovědí AI (`strstr`)**
   - Původní kód hledal `"content"`, `"NOTEXT"` a kategorie pomocí `strstr`. U modelů s uvažováním (`<think>...</think>`) nebo delší odpovědí to často trefilo špatné slovo uvnitř myšlenkového bloku. Navíc vůbec nerozuměl české diakritice (`lidé`, `zvířata`, `účtenka`).
   - **Nově:** Plnohodnotný JSON parser, automatické odstranění `<think>...</think>` / `reasoning_content`, podpora vypnutí thinking režimu, strukturovaná JSON odpověď se stupněm jistoty (`0–100 %`) a převodem českých synonym i diakritiky.
2. **Neefektivní obrázky pro AI**
   - Původní program posílal **nekomprimovaný PNG** ze shell miniatury (`SIIGBF_THUMBNAILONLY`), která měla často jen 256 px (nečitelný text!) a ignorovala EXIF otočení.
   - **Nově:** Přímé dekódování přes Windows WIC **včetně EXIF rotace** + rychlá komprese do **JPEG** (volitelné rozlišení 512 / 768 / 1024 / 1280 px) — až 15× menší přenos a mnohem čitelnější text.
3. **Nepřesná detekce rozmazání a pohybové neostrosti**
   - Původní `sharpness()` používal špatnou stopu kovarianční matice (`2*Cov(dxx,dyy)`), brał 3. nejostřejší dlaždici `v[253]` (jeden hot pixel nebo vodoznak oklamal celý snímek), neměl odhad šumu (vysoké ISO vypadalo „ostře“) a rovné linie budov/žaluzií chybně označoval jako pohybové rozmazání.
   - **Nově:** Modifikovaný Laplacián (`|dxx| + |dyy|`) + Tenengrad (Sobel) + **Immerkaer odhad šumu**, 92. percentil s váhou na střed obrazu (**ochrana portrétů s bokehem**), a analýza směrové koherence napříč dlaždicemi + **volitelné AI ověření hraničních a označených fotek**.
4. **Podobné fotky**
   - Původní pouze 64bit dHash bez tranzitivního seskupování (řetězec `A~B`, `B~C` se rozpadl) a s únikem paměti (`free(s)` chybělo).
   - **Nově:** Kombinace **pHash (DCT 32×32) + dHash + dHash vnitřního výřezu + 4×4 barevná mapa** + **Union-Find** + ochrana proti jednolitým plochám + **volitelné AI porovnání hraničních dvojic**.
5. **Expozice a výběr nejlepší fotky**
   - **Nově:** Plný 256-stupňový histogram + per-channel RGB ořez + detekce high-key/low-key snímků (sníh, noc, silueta) s **AI ověřením**. U sérií (`Vybrat nejlepší`) umí AI porota porovnat **2 až 6 fotek najednou** (ostrost subjektu, otevřené oči, výraz, kompozice).
6. **Chybějící bezpečnost a přehled**
   - **Nově:** **Zkušební režim (Dry-Run)**, složka **`_Ke_Kontrole`** pro nejisté výsledky pod nastavenou minimální jistotou, tlačítko **`Vrátit přesuny (Undo)`** podle deníku `_FotoFiltr_log.jsonl`, **tmavá HTML vizuální galerie** (`_FotoFiltr_galerie.html`) s miniaturami, filtry a vyhledáváním, a **CSV report** pro Excel.
7. **Vláknová bezpečnost a UX**
   - Původní kód přímo zapisoval do GUI ovládacích prvků z pracovního vlákna (riziko pádu/zamrznutí).
   - **Nově:** 100% vláknově bezpečná komunikace přes `PostMessageW`, moderní dialog výběru složky, měnitelná velikost okna, Per-Monitor v2 DPI, podpora dlouhých cest (`\\?\`), progress bar s ETA a ukládání nastavení do `FotoFiltrAI.ini`.

## Rychlý start

1. Spusť lokální AI server (např. **LM Studio** → Developer → Start Server, nebo **Ollama**).
2. Doporučené modely s podporou obrázků (vision):
   - **Qwen2.5-VL-7B-Instruct** / **Qwen3-VL** (výborná přesnost i na text v češtině)
   - **Gemma 3 (4B / 12B)** (skvělý poměr rychlost/kvalita)
   - **MiniCPM-V / LLaVA / Pixtral** (fungují také přes OpenAI API)
3. Otevři `FotoFiltrAI.exe`, vyber server (`LM Studio`, `Ollama`, `llama.cpp` nebo `Vlastní URL`), klikni **`Načíst modely`** a pak **`Test AI`**.
4. Vyber složku (nebo ji přetáhni myší do okna).
5. Pro první zkoušku nech zaškrtnutý **`Zkušební režim`** — po dokončení se otevře HTML galerie `_FotoFiltr_galerie.html`, kde uvidíš náhled každé fotky, skóre i důvod rozhodnutí AI.

## Co znamenají výstupní složky

- `_Podobne\skupina_0001\...` — seskupené podobné fotky / duplicity
- `_Rozmazane\rozmazane` a `_Rozmazane\pohybove` — rozmazané fotky
- `_Expozice\preexponovane` a `_Expozice\podexponovane` — zkažená expozice
- `_Horsi\<nazev_nejlepsi>\` — horší snímky z vybrané série
- `_Roztridene\s_textem\<kategorie>` a `_Roztridene\bez_textu\<kategorie>` — roztříděné podle textu a tématu
- `_Filtr_AI\vyhovuje` — fotky odpovídající tvému vlastnímu popisu
- `_Serie\macro_xxxx`, `_Serie\panorama_xxxx`, `_Serie\hdr_xxxx` — detekované série
- `_Ke_Kontrole\...` — nejisté případy (jistota AI < nastavené minimum) pro rychlou ruční kontrolu

## Opětovná kompilace (volitelné)

Z Linuxu pomocí `mingw-w64`:
```bash
./build.sh
```
