#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "core_ai_prompts.hpp"
#include "core_json.hpp"
#include "win_fileops.hpp"
#include "win_http.hpp"
#include "win_imaging.hpp"
#include "workflows.hpp"
#include <algorithm>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <string>
#include <vector>
#include <windows.h>

using namespace ff;

namespace {

enum CtrlId {
    ID_PATH = 100,
    ID_BROWSE,
    ID_OPEN_DIR,
    ID_CHK_SUB,
    ID_CHK_DRY,
    ID_CHK_GEN_REPORTS,
    ID_CHK_OPEN_HTML,

    ID_AI_PRESET = 120,
    ID_AI_URL,
    ID_AI_KEY,
    ID_AI_MODEL,
    ID_AI_FETCH,
    ID_AI_TEST,
    ID_AI_RES,
    ID_AI_CONF,
    ID_SENS,
    ID_LANG,
    ID_CHK_AI_VERIFY,
    ID_CHK_NO_THINK,

    ID_BTN_EXACT = 200,
    ID_BTN_SIMILAR,
    ID_BTN_BLUR,
    ID_BTN_EXPOSURE,
    ID_BTN_BEST,
    ID_BTN_CLASSIFY,
    ID_BTN_MACRO,
    ID_BTN_PANO,
    ID_BTN_HDR,
    ID_HDR_COUNT,
    ID_CATEGORIES,
    ID_CUSTOM_PROMPT,
    ID_BTN_CUSTOM,

    ID_PROGRESS = 300,
    ID_STATUS,
    ID_BTN_STOP,
    ID_BTN_UNDO,
    ID_BTN_HTML,
    ID_BTN_CLEAR,
    ID_LOG
};

enum AppMsg {
    WM_APP_LOG = WM_APP + 1,
    WM_APP_PROGRESS,
    WM_APP_CONFIRM,
    WM_APP_DONE,
    WM_APP_MODELS
};

struct ProgressPayload {
    int cur;
    int total;
    std::wstring text;
};

struct ConfirmPayload {
    std::wstring title;
    std::wstring message;
};

struct ModelsPayload {
    bool ok;
    std::vector<std::string> models;
    std::string msg_cz;
};

struct WorkArgs {
    HWND hwnd;
    WorkflowMode mode;
    std::wstring root;
    AppConfig cfg;
};

static HWND g_win = nullptr;
static HFONT g_font = nullptr;
static HFONT g_font_bold = nullptr;
static HFONT g_font_mono = nullptr;
static UINT g_dpi = 96;
static volatile LONG g_stop = 0;
static bool g_busy = false;
static int g_lang_cur = 1;
static bool g_log_has_activity = false;
static std::wstring g_last_html;

// Control handles for clean WM_SIZE reflow
static HWND g_gb_folder, g_lbl_path, g_path, g_btn_browse, g_btn_opendir;
static HWND g_chk_sub, g_chk_dry, g_chk_gen_reports, g_chk_open_html;

static HWND g_gb_ai, g_lbl_preset, g_ai_preset, g_lbl_url, g_ai_url, g_lbl_key, g_ai_key;
static HWND g_lbl_model, g_ai_model, g_btn_fetch, g_btn_test;
static HWND g_lbl_res, g_ai_res, g_lbl_conf, g_ai_conf, g_lbl_sens, g_sens, g_lbl_lang, g_lang;
static HWND g_chk_ai_verify, g_chk_no_think;

static HWND g_gb_actions;
static HWND g_btn_exact, g_btn_similar, g_btn_blur, g_btn_exposure, g_btn_best;
static HWND g_btn_classify, g_btn_macro, g_btn_pano, g_btn_hdr, g_lbl_hdr, g_hdr_count;
static HWND g_lbl_cats, g_cats, g_lbl_custom, g_custom, g_btn_custom;

static HWND g_progress, g_status;
static HWND g_btn_stop, g_btn_undo, g_btn_html, g_btn_clear;
static HWND g_log;

inline int S(int px) { return MulDiv(px, static_cast<int>(g_dpi), 96); }

const wchar_t* tr(int lang, const wchar_t* en, const wchar_t* cz, const wchar_t* es,
                  const wchar_t* ru, const wchar_t* ja) {
    switch (lang) {
        case 0: return cz;
        case 2: return es;
        case 3: return ru;
        case 4: return ja;
        default: return en;
    }
}

std::wstring get_text(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return L"";
    std::wstring s(static_cast<size_t>(len), L'\0');
    GetWindowTextW(h, &s[0], len + 1);
    return s;
}

void set_text_utf8(HWND h, const std::string& utf8) {
    SetWindowTextW(h, utf8_to_wide(utf8).c_str());
}

void append_log(const std::wstring& line_w) {
    std::wstring crlf;
    crlf.reserve(line_w.size() + 8);
    for (wchar_t ch : line_w) {
        if (ch == L'\n') crlf.push_back(L'\r');
        crlf.push_back(ch);
    }
    int end = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, end, end);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(crlf.c_str()));
    g_log_has_activity = true;
}

void append_log_utf8(const std::string& s) {
    append_log(utf8_to_wide(s));
}

const wchar_t* default_categories(int lang) {
    return tr(lang,
        L"people, animals, nature, city, food, vehicles, documents, screenshots, other",
        L"lide, zvirata, priroda, mesto, jidlo, vozidla, dokumenty, screenshoty, ostatni",
        L"personas, animales, naturaleza, ciudad, comida, vehiculos, documentos, capturas, otros",
        L"люди, животные, природа, город, еда, транспорт, документы, скриншоты, другое",
        L"人物, 動物, 自然, 街並み, 食べ物, 乗り物, 書類, スクリーンショット, その他");
}

const wchar_t* default_custom_prompt(int lang) {
    return tr(lang,
        L"photos with a dog or cat",
        L"fotky, kde je pes nebo kočka",
        L"fotos con un perro o un gato",
        L"фото с собакой или кошкой",
        L"犬や猫が写っている写真");
}

bool is_default_categories(const std::wstring& s) {
    if (s.empty()) return true;
    for (int i = 0; i <= 4; ++i) {
        if (s == default_categories(i)) return true;
    }
    return false;
}

bool is_default_custom_prompt(const std::wstring& s) {
    if (s.empty()) return true;
    for (int i = 0; i <= 4; ++i) {
        if (s == default_custom_prompt(i)) return true;
    }
    return false;
}

const wchar_t* startup_banner(int lang) {
    return tr(lang,
        L"FotoFiltr AI v2.4 ready.\n"
        L"Tips for accurate results:\n"
        L"  • Start a server in LM Studio / Ollama and load a vision model (e.g. Gemma 4, Qwen3-VL, Qwen3.5).\n"
        L"  • Click \"Load models\" and then \"Test AI\" to verify the connection.\n"
        L"  • Try checking \"Dry-run\" first — nothing is moved and an interactive HTML gallery opens.\n"
        L"  • Uncertain photos (below \"Min. confidence %\") are safely moved to _Review.\n\n",
        L"FotoFiltr AI v2.4 připraven.\n"
        L"Tipy pro přesné výsledky:\n"
        L"  • V LM Studio / Ollama spusť server a načti vision model (např. Gemma 4, Qwen3-VL, Qwen3.5).\n"
        L"  • Klikni na \"Načíst modely\" a pak \"Test AI\" pro kontrolu spojení.\n"
        L"  • Zkus nejdřív zaškrtnout \"Zkušební režim\" — nic se nepřesune a otevře se přehledná HTML galerie.\n"
        L"  • Nejisté fotky (pod \"Min. jistota %\") se přesouvají bezpečně do _Ke_Kontrole.\n\n",
        L"FotoFiltr AI v2.4 listo.\n"
        L"Consejos para resultados precisos:\n"
        L"  • Inicia el servidor en LM Studio / Ollama y carga un modelo de visión (p. ej. Gemma 4, Qwen3-VL, Qwen3.5).\n"
        L"  • Haz clic en \"Cargar modelos\" y luego en \"Probar IA\" para verificar la conexión.\n"
        L"  • Prueba primero con \"Simulación\" — no se moverá nada y se abrirá la galería HTML.\n"
        L"  • Las fotos dudosas (debajo de \"Confianza mín. %\") se mueven de forma segura a _Revision.\n\n",
        L"FotoFiltr AI v2.4 готов к работе.\n"
        L"Советы для точных результатов:\n"
        L"  • Запустите сервер в LM Studio / Ollama и загрузите vision-модель (например, Gemma 4, Qwen3-VL, Qwen3.5).\n"
        L"  • Нажмите «Загрузить модели», а затем «Проверить ИИ» для проверки соединения.\n"
        L"  • Сначала включите «Пробный запуск» — файлы не перемещаются, откроется HTML-галерея.\n"
        L"  • Сомнительные фото (ниже «Мин. уверенность %») безопасно перемещаются в _На_проверку.\n\n",
        L"FotoFiltr AI v2.4 の準備が完了しました。\n"
        L"高精度な結果を得るヒント:\n"
        L"  • LM Studio / Ollama でサーバーを起動し、ビジョンモデル（Gemma 4、Qwen3-VL、Qwen3.5 など）を読み込んでください。\n"
        L"  • 「モデルを読み込む」→「AI をテスト」をクリックして接続を確認してください。\n"
        L"  • 初回は「ドライラン」を有効にしてください — ファイルは移動せず、HTML ギャラリーが開きます。\n"
        L"  • 不確かな写真（「最小信頼度 %」未満）は安全に _要確認 へ移動されます。\n\n");
}

void set_startup_banner(int lang) {
    if (!g_log) return;
    std::wstring line_w = startup_banner(lang);
    std::wstring crlf;
    crlf.reserve(line_w.size() + 16);
    for (wchar_t ch : line_w) {
        if (ch == L'\n') crlf.push_back(L'\r');
        crlf.push_back(ch);
    }
    SetWindowTextW(g_log, crlf.c_str());
    g_log_has_activity = false;
}

HWND mk(const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex_style, int id, HFONT font = nullptr) {
    HWND h = CreateWindowExW(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, g_win, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : g_font), TRUE);
    return h;
}

void apply_language_ui(int lang) {
    lang = std::clamp(lang, 0, 4);
    g_lang_cur = lang;
    SetWindowTextW(g_win, tr(lang, L"FotoFiltr AI v2.4 — Local AI Photo Filtering & Sorting",
        L"FotoFiltr AI v2.4 — Filtrování fotek s lokální AI",
        L"FotoFiltr AI v2.4 — Filtrado y organización de fotos con IA local",
        L"FotoFiltr AI v2.4 — Фильтрация и сортировка фото с локальным ИИ",
        L"FotoFiltr AI v2.4 — ローカル AI 写真フィルタリング・整理"));
    if (g_cats && is_default_categories(get_text(g_cats))) {
        SetWindowTextW(g_cats, default_categories(lang));
    }
    if (g_custom && is_default_custom_prompt(get_text(g_custom))) {
        SetWindowTextW(g_custom, default_custom_prompt(lang));
    }
    if (g_log && !g_log_has_activity) {
        set_startup_banner(lang);
    }

    SetWindowTextW(g_gb_folder, tr(lang, L"Photo folder (drag & drop supported)", L"Složka s fotkami (lze sem i přetáhnout)", L"Carpeta de fotos (también puedes arrastrar y soltar)", L"Папка с фотографиями (поддерживается перетаскивание)", L"写真フォルダー（ドラッグ＆ドロップ対応）"));
    SetWindowTextW(g_lbl_path, tr(lang, L"Folder:", L"Složka:", L"Carpeta:", L"Папка:", L"フォルダー:"));
    SetWindowTextW(g_btn_browse, tr(lang, L"Browse…", L"Procházet…", L"Examinar…", L"Обзор…", L"参照…"));
    SetWindowTextW(g_btn_opendir, tr(lang, L"Open", L"Otevřít", L"Abrir", L"Открыть", L"開く"));
    SetWindowTextW(g_chk_sub, tr(lang, L"Include subfolders", L"Zahrnout podsložky", L"Incluir subcarpetas", L"Включая вложенные папки", L"サブフォルダーを含める"));
    SetWindowTextW(g_chk_dry, tr(lang, L"Dry-run (preview only, no moves)", L"Zkušební režim (jen náhled, nepřesouvat)", L"Simulación (solo vista previa, sin mover archivos)", L"Пробный запуск (только просмотр, без перемещения)", L"ドライラン（プレビューのみ、移動なし）"));
    SetWindowTextW(g_chk_gen_reports, tr(lang, L"Generate HTML/CSV reports", L"Generovat HTML/CSV reporty", L"Generar informes HTML/CSV", L"Создавать отчеты HTML/CSV", L"HTML/CSV レポートを生成"));
    SetWindowTextW(g_chk_open_html, tr(lang, L"Open HTML gallery when done", L"Otevřít HTML galerii po dokončení", L"Abrir la galería HTML al terminar", L"Открыть HTML-галерею после завершения", L"完了後に HTML ギャラリーを開く"));

    SetWindowTextW(g_gb_ai, tr(lang, L"Local AI server (OpenAI compatible — LM Studio, Ollama, llama.cpp)", L"Lokální AI server (OpenAI kompatibilní — LM Studio, Ollama, llama.cpp)", L"Servidor de IA local (compatible con OpenAI — LM Studio, Ollama, llama.cpp)", L"Локальный сервер ИИ (совместимый с OpenAI — LM Studio, Ollama, llama.cpp)", L"ローカル AI サーバー（OpenAI 互換 — LM Studio、Ollama、llama.cpp）"));
    SetWindowTextW(g_lbl_preset, tr(lang, L"Server:", L"Server:", L"Servidor:", L"Сервер:", L"サーバー:"));
    int preset_sel = static_cast<int>(SendMessageW(g_ai_preset, CB_GETCURSEL, 0, 0));
    if (preset_sel < 0) preset_sel = 0;
    SendMessageW(g_ai_preset, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"LM Studio (1234)"));
    SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ollama (11434)"));
    SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"llama.cpp (8080)"));
    SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr(lang, L"Custom URL", L"Vlastní URL", L"URL personalizada", L"Свой URL", L"カスタム URL")));
    SendMessageW(g_ai_preset, CB_SETCURSEL, preset_sel, 0);

    SetWindowTextW(g_lbl_key, tr(lang, L"API key:", L"API klíč:", L"Clave API:", L"Ключ API:", L"API キー:"));
    SetWindowTextW(g_btn_fetch, tr(lang, L"Load models", L"Načíst modely", L"Cargar modelos", L"Загрузить модели", L"モデルを読み込む"));
    SetWindowTextW(g_btn_test, tr(lang, L"Test AI", L"Test AI", L"Probar IA", L"Проверить ИИ", L"AI をテスト"));
    SetWindowTextW(g_lbl_model, tr(lang, L"Model:", L"Model:", L"Modelo:", L"Модель:", L"モデル:"));
    SetWindowTextW(g_lbl_res, tr(lang, L"AI size:", L"Rozlišení AI:", L"Tamaño IA:", L"Размер ИИ:", L"AI 画像サイズ:"));
    SetWindowTextW(g_lbl_conf, tr(lang, L"Min. conf (%):", L"Min. jistota (%):", L"Conf. mín. (%):", L"Мин. ув. (%):", L"最低信頼度 (%):"));
    SetWindowTextW(g_lbl_sens, tr(lang, L"Sensitivity:", L"Citlivost:", L"Sens.:", L"Чувств.:", L"感度:"));

    int sens_sel = static_cast<int>(SendMessageW(g_sens, CB_GETCURSEL, 0, 0));
    if (sens_sel < 0) sens_sel = 1;
    SendMessageW(g_sens, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr(lang, L"Strict (fewer)", L"Přísná (méně)", L"Estricta (menos)", L"Строгая (меньше)", L"厳しめ（少なめ）")));
    SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr(lang, L"Balanced", L"Vyvážená", L"Equilibrada", L"Сбалансированная", L"標準")));
    SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr(lang, L"Aggressive", L"Citlivější", L"Más sensible", L"Повышенная", L"積極的")));
    SendMessageW(g_sens, CB_SETCURSEL, sens_sel, 0);

    SetWindowTextW(g_lbl_lang, tr(lang, L"Language:", L"Jazyk:", L"Idioma:", L"Язык:", L"言語:"));
    SetWindowTextW(g_chk_ai_verify, tr(lang, L"Hybrid AI verification (blur dual-crop, exposure, similar, best)", L"Hybridní AI ověření (rozmazání 2 výřezy, expozice, podobné, nejlepší)", L"Verificación híbrida con IA (desenfoque, exposición, similitud y mejor foto)", L"Гибридная проверка ИИ (резкость, экспозиция, похожие и лучший кадр)", L"AI ハイブリッド検証（ぼけ・露出・類似写真・ベストショット）"));
    SetWindowTextW(g_chk_no_think, tr(lang, L"Disable thinking mode (faster)", L"Vypnout thinking režim (rychlejší)", L"Desactivar el modo de razonamiento (más rápido)", L"Отключить режим рассуждений (быстрее)", L"思考モードを無効化（高速化）"));

    SetWindowTextW(g_gb_actions, tr(lang, L"Filtering & sorting actions", L"Akce filtrování a třídění", L"Acciones de filtrado y clasificación", L"Фильтрация и сортировка", L"フィルター・整理機能"));
    SetWindowTextW(g_btn_exact, tr(lang, L"Exact duplicates", L"Přesné duplikáty", L"Duplicados exactos", L"Точные дубликаты", L"完全一致の重複"));
    SetWindowTextW(g_btn_similar, tr(lang, L"Similar photos", L"Podobné fotky", L"Fotos similares", L"Похожие фото", L"類似写真"));
    SetWindowTextW(g_btn_blur, tr(lang, L"Blurry photos", L"Rozmazané fotky", L"Fotos borrosas", L"Размытые фото", L"ぼけ・手ブレ写真"));
    SetWindowTextW(g_btn_exposure, tr(lang, L"Exposure", L"Expozice", L"Exposición", L"Экспозиция", L"露出"));
    SetWindowTextW(g_btn_best, tr(lang, L"Pick best", L"Vybrat nejlepší", L"Elegir la mejor", L"Выбрать лучший кадр", L"ベストショット選択"));
    SetWindowTextW(g_btn_classify, tr(lang, L"Sort (text + topic)", L"Třídit (text + téma)", L"Clasificar (texto + tema)", L"Сортировка (текст + тема)", L"分類（テキスト＋テーマ）"));
    SetWindowTextW(g_btn_macro, tr(lang, L"Macro series", L"Makro série", L"Serie macro", L"Макросерия", L"マクロ撮影シリーズ"));
    SetWindowTextW(g_btn_pano, tr(lang, L"Panorama", L"Panorama", L"Panorámica", L"Панорама", L"パノラマ"));
    SetWindowTextW(g_btn_hdr, tr(lang, L"HDR series", L"HDR série", L"Serie HDR", L"HDR-серия", L"HDR シリーズ"));
    SetWindowTextW(g_lbl_cats, tr(lang, L"Categories (CSV):", L"Kategorie (CSV):", L"Categorías (CSV):", L"Категории (CSV):", L"カテゴリ（CSV）:"));
    SetWindowTextW(g_lbl_custom, tr(lang, L"Custom AI filter:", L"Vlastní AI filtr:", L"Filtro de IA personalizado:", L"Пользовательский фильтр ИИ:", L"カスタム AI フィルター:"));
    SetWindowTextW(g_btn_custom, tr(lang, L"Filter by prompt", L"Filtrovat podle popisu", L"Filtrar por descripción", L"Фильтр по описанию", L"プロンプトで絞り込む"));

    SetWindowTextW(g_btn_stop, tr(lang, L"Stop", L"Zastavit", L"Detener", L"Остановить", L"停止"));
    SetWindowTextW(g_btn_undo, tr(lang, L"Undo last move", L"Vrátit přesuny (Undo)", L"Deshacer último movimiento", L"Отменить последнее перемещение", L"最後の移動を元に戻す"));
    SetWindowTextW(g_btn_html, tr(lang, L"Open HTML gallery", L"Otevřít HTML náhled", L"Abrir galería HTML", L"Открыть HTML-галерею", L"HTML ギャラリーを開く"));
    SetWindowTextW(g_btn_clear, tr(lang, L"Clear log", L"Vyčistit log", L"Borrar registro", L"Очистить журнал", L"ログを消去"));
    if (!g_busy) {
        SetWindowTextW(g_status, tr(lang, L"Ready — select or drag & drop a folder into the window.", L"Připraveno — vyber složku nebo ji přetáhni do okna.", L"Listo — selecciona o arrastra una carpeta a la ventana.", L"Готово — выберите или перетащите папку в окно.", L"準備完了 — フォルダーを選択するか、ウィンドウにドラッグ＆ドロップしてください。"));
    }
}

AppConfig read_config_from_ui() {
    AppConfig c;
    c.last_folder = wide_to_utf8(get_text(g_path));
    c.include_subfolders = (SendMessageW(g_chk_sub, BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.dry_run = (SendMessageW(g_chk_dry, BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.generate_reports = (SendMessageW(g_chk_gen_reports, BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.open_html_after = (SendMessageW(g_chk_open_html, BM_GETCHECK, 0, 0) == BST_CHECKED);

    c.ai_preset = static_cast<int>(SendMessageW(g_ai_preset, CB_GETCURSEL, 0, 0));
    if (c.ai_preset < 0) c.ai_preset = 0;
    c.server_url = wide_to_utf8(get_text(g_ai_url));
    c.api_key = wide_to_utf8(get_text(g_ai_key));
    c.model = wide_to_utf8(get_text(g_ai_model));

    int res_idx = static_cast<int>(SendMessageW(g_ai_res, CB_GETCURSEL, 0, 0));
    static const int kRes[] = {512, 768, 1024, 1280};
    c.jpeg_max_side = (res_idx >= 0 && res_idx < 4) ? kRes[res_idx] : 768;

    int conf_val = _wtoi(get_text(g_ai_conf).c_str());
    c.min_confidence = std::clamp(conf_val, 0, 100);

    c.sensitivity = std::clamp(static_cast<int>(SendMessageW(g_sens, CB_GETCURSEL, 0, 0)), 0, 2);
    c.language = std::clamp(static_cast<int>(SendMessageW(g_lang, CB_GETCURSEL, 0, 0)), 0, 4);
    c.use_ai_verify = (SendMessageW(g_chk_ai_verify, BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.disable_thinking = (SendMessageW(g_chk_no_think, BM_GETCHECK, 0, 0) == BST_CHECKED);

    c.hdr_count = std::clamp(static_cast<int>(SendMessageW(g_hdr_count, CB_GETCURSEL, 0, 0)), 0, 3);
    c.categories = wide_to_utf8(get_text(g_cats));
    c.custom_prompt = wide_to_utf8(get_text(g_custom));
    return c;
}

void apply_config_to_ui(const AppConfig& c) {
    set_text_utf8(g_path, c.last_folder);
    SendMessageW(g_chk_sub, BM_SETCHECK, c.include_subfolders ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_dry, BM_SETCHECK, c.dry_run ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_gen_reports, BM_SETCHECK, c.generate_reports ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_open_html, BM_SETCHECK, c.open_html_after ? BST_CHECKED : BST_UNCHECKED, 0);

    SendMessageW(g_ai_preset, CB_SETCURSEL, std::clamp(c.ai_preset, 0, 3), 0);
    set_text_utf8(g_ai_url, c.server_url);
    set_text_utf8(g_ai_key, c.api_key);
    set_text_utf8(g_ai_model, c.model);

    int res_idx = 1;
    if (c.jpeg_max_side <= 512) res_idx = 0;
    else if (c.jpeg_max_side <= 768) res_idx = 1;
    else if (c.jpeg_max_side <= 1024) res_idx = 2;
    else res_idx = 3;
    SendMessageW(g_ai_res, CB_SETCURSEL, res_idx, 0);

    SetWindowTextW(g_ai_conf, std::to_wstring(c.min_confidence).c_str());
    SendMessageW(g_sens, CB_SETCURSEL, std::clamp(c.sensitivity, 0, 2), 0);
    SendMessageW(g_lang, CB_SETCURSEL, std::clamp(c.language, 0, 4), 0);
    SendMessageW(g_chk_ai_verify, BM_SETCHECK, c.use_ai_verify ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk_no_think, BM_SETCHECK, c.disable_thinking ? BST_CHECKED : BST_UNCHECKED, 0);

    SendMessageW(g_hdr_count, CB_SETCURSEL, std::clamp(c.hdr_count, 0, 3), 0);
    set_text_utf8(g_cats, c.categories);
    set_text_utf8(g_custom, c.custom_prompt);
    apply_language_ui(c.language);
}

void set_busy(bool b) {
    g_busy = b;
    HWND toggle[] = {
        g_path, g_btn_browse, g_chk_sub, g_chk_dry, g_chk_gen_reports,
        g_ai_preset, g_ai_url, g_ai_key, g_ai_model, g_btn_fetch, g_btn_test,
        g_ai_res, g_ai_conf, g_sens, g_lang, g_chk_ai_verify, g_chk_no_think,
        g_btn_exact, g_btn_similar, g_btn_blur, g_btn_exposure, g_btn_best,
        g_btn_classify, g_btn_macro, g_btn_pano, g_btn_hdr, g_hdr_count,
        g_cats, g_custom, g_btn_custom, g_btn_undo
    };
    for (HWND h : toggle) EnableWindow(h, !b);
    bool gen_rep = (SendMessageW(g_chk_gen_reports, BM_GETCHECK, 0, 0) == BST_CHECKED);
    EnableWindow(g_chk_open_html, !b && gen_rep);
    EnableWindow(g_btn_stop, b);
    EnableWindow(g_btn_html, !b && !g_last_html.empty());
}

void layout_controls(int W, int H) {
    const int pad = S(12);
    const int inner = pad + S(12);
    const int cw = std::max(S(760), W - pad * 2);
    const int iw = cw - S(24);
    int y = S(10);

    // Group 1: Složka / Folder
    int g1h = S(84);
    MoveWindow(g_gb_folder, pad, y, cw, g1h, TRUE);
    int ry = y + S(24);
    MoveWindow(g_lbl_path, inner, ry + S(4), S(60), S(20), TRUE);
    int btn_w1 = S(100), btn_w2 = S(82);
    int edit_w = iw - S(64) - btn_w1 - btn_w2 - S(16);
    MoveWindow(g_path, inner + S(64), ry, edit_w, S(26), TRUE);
    MoveWindow(g_btn_browse, inner + S(64) + edit_w + S(8), ry - S(1), btn_w1, S(28), TRUE);
    MoveWindow(g_btn_opendir, inner + S(64) + edit_w + btn_w1 + S(16), ry - S(1), btn_w2, S(28), TRUE);

    ry += S(32);
    MoveWindow(g_chk_sub, inner, ry, S(148), S(22), TRUE);
    MoveWindow(g_chk_dry, inner + S(154), ry, S(258), S(22), TRUE);
    MoveWindow(g_chk_gen_reports, inner + S(418), ry, S(202), S(22), TRUE);
    MoveWindow(g_chk_open_html, inner + S(626), ry, std::max(S(180), iw - S(626)), S(22), TRUE);

    y += g1h + S(8);

    // Group 2: Lokální AI
    int g2h = S(142);
    MoveWindow(g_gb_ai, pad, y, cw, g2h, TRUE);
    ry = y + S(24);
    MoveWindow(g_lbl_preset, inner, ry + S(4), S(54), S(20), TRUE);
    MoveWindow(g_ai_preset, inner + S(56), ry, S(165), S(200), TRUE);
    MoveWindow(g_lbl_url, inner + S(234), ry + S(4), S(38), S(20), TRUE);
    int url_w = std::max(S(210), iw - S(520));
    MoveWindow(g_ai_url, inner + S(274), ry, url_w, S(25), TRUE);
    MoveWindow(g_lbl_key, inner + S(284) + url_w, ry + S(4), S(58), S(20), TRUE);
    MoveWindow(g_ai_key, inner + S(344) + url_w, ry, std::max(S(110), iw - S(344) - url_w), S(25), TRUE);

    ry += S(31);
    MoveWindow(g_lbl_model, inner, ry + S(4), S(54), S(20), TRUE);
    int m_btn1 = S(116), m_btn2 = S(68);
    int m_w = iw - S(56) - m_btn1 - m_btn2 - S(16);
    MoveWindow(g_ai_model, inner + S(56), ry, m_w, S(260), TRUE);
    MoveWindow(g_btn_fetch, inner + S(56) + m_w + S(8), ry - S(1), m_btn1, S(27), TRUE);
    MoveWindow(g_btn_test, inner + S(56) + m_w + m_btn1 + S(16), ry - S(1), m_btn2, S(27), TRUE);

    ry += S(31);
    MoveWindow(g_lbl_res, inner, ry + S(4), S(82), S(20), TRUE);
    MoveWindow(g_ai_res, inner + S(84), ry, S(104), S(160), TRUE);
    MoveWindow(g_lbl_conf, inner + S(202), ry + S(4), S(96), S(20), TRUE);
    MoveWindow(g_ai_conf, inner + S(300), ry, S(50), S(24), TRUE);
    MoveWindow(g_lbl_sens, inner + S(366), ry + S(4), S(74), S(20), TRUE);
    MoveWindow(g_sens, inner + S(442), ry, S(128), S(160), TRUE);
    MoveWindow(g_lbl_lang, inner + S(586), ry + S(4), S(68), S(20), TRUE);
    MoveWindow(g_lang, inner + S(656), ry, std::max(S(118), std::min(S(160), iw - S(656))), S(160), TRUE);

    ry += S(30);
    MoveWindow(g_chk_ai_verify, inner, ry, S(468), S(22), TRUE);
    MoveWindow(g_chk_no_think, inner + S(478), ry, std::max(S(240), iw - S(478)), S(22), TRUE);

    y += g2h + S(8);

    // Group 3: Akce
    int g3h = S(168);
    MoveWindow(g_gb_actions, pad, y, cw, g3h, TRUE);
    ry = y + S(24);
    int gap = S(8);
    int bw5 = (iw - gap * 4) / 5;
    MoveWindow(g_btn_exact,    inner + (bw5 + gap) * 0, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_similar,  inner + (bw5 + gap) * 1, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_blur,     inner + (bw5 + gap) * 2, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_exposure, inner + (bw5 + gap) * 3, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_best,     inner + (bw5 + gap) * 4, ry, bw5, S(31), TRUE);

    ry += S(37);
    MoveWindow(g_btn_classify, inner + (bw5 + gap) * 0, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_macro,    inner + (bw5 + gap) * 1, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_pano,     inner + (bw5 + gap) * 2, ry, bw5, S(31), TRUE);
    MoveWindow(g_btn_hdr,      inner + (bw5 + gap) * 3, ry, bw5, S(31), TRUE);
    int hx = inner + (bw5 + gap) * 4;
    MoveWindow(g_lbl_hdr,   hx, ry + S(7), S(42), S(20), TRUE);
    MoveWindow(g_hdr_count, hx + S(44), ry + S(3), std::max(S(74), bw5 - S(44)), S(160), TRUE);

    ry += S(38);
    MoveWindow(g_lbl_cats, inner, ry + S(4), S(100), S(20), TRUE);
    MoveWindow(g_cats, inner + S(104), ry, iw - S(104), S(25), TRUE);

    ry += S(31);
    MoveWindow(g_lbl_custom, inner, ry + S(4), S(100), S(20), TRUE);
    int cbw = S(178);
    MoveWindow(g_custom, inner + S(104), ry, iw - S(104) - cbw - S(8), S(25), TRUE);
    MoveWindow(g_btn_custom, inner + iw - cbw, ry - S(1), cbw, S(28), TRUE);

    y += g3h + S(10);

    // Status + progress + control row
    MoveWindow(g_progress, pad, y, cw, S(16), TRUE);
    y += S(20);
    int ctrl_w = S(90) + S(162) + S(150) + S(98) + S(24);
    MoveWindow(g_status, pad, y + S(5), std::max(S(200), cw - ctrl_w - S(10)), S(22), TRUE);
    int bx = pad + cw - ctrl_w;
    MoveWindow(g_btn_stop,  bx, y, S(90), S(28), TRUE); bx += S(98);
    MoveWindow(g_btn_undo,  bx, y, S(162), S(28), TRUE); bx += S(170);
    MoveWindow(g_btn_html,  bx, y, S(150), S(28), TRUE); bx += S(158);
    MoveWindow(g_btn_clear, bx, y, S(98), S(28), TRUE);

    y += S(36);
    int log_h = std::max(S(120), H - y - pad);
    MoveWindow(g_log, pad, y, cw, log_h, TRUE);
}

std::wstring pick_folder_modern(HWND owner, const std::wstring& initial) {
    std::wstring result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(tr(g_lang_cur, L"Select a photo folder", L"Vyber složku s fotkami", L"Selecciona una carpeta de fotos", L"Выберите папку с фотографиями", L"写真フォルダーを選択"));
        if (!initial.empty()) {
            IShellItem* si = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&si))) && si) {
                dlg->SetFolder(si);
                si->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* si = nullptr;
            if (SUCCEEDED(dlg->GetResult(&si)) && si) {
                PWSTR psz = nullptr;
                if (SUCCEEDED(si->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                    result = psz;
                    CoTaskMemFree(psz);
                }
                si->Release();
            }
        }
        dlg->Release();
    }
    return result;
}

DWORD WINAPI fetch_models_thread(LPVOID param) {
    auto* ep = static_cast<AiEndpoint*>(param);
    ModelsPayload* mp = new ModelsPayload();
    mp->ok = ai_list_models(*ep, mp->models, mp->msg_cz);
    if (mp->ok) {
        mp->msg_cz = "Načteno modelů: " + std::to_string(mp->models.size());
    }
    delete ep;
    PostMessageW(g_win, WM_APP_MODELS, 0, reinterpret_cast<LPARAM>(mp));
    return 0;
}

DWORD WINAPI test_ai_thread(LPVOID param) {
    auto* ep = static_cast<AiEndpoint*>(param);
    std::string summary;
    bool ok = ai_test_connection(*ep, summary);
    delete ep;
    std::wstring* msg = new std::wstring(utf8_to_wide((ok ? "[TEST AI] " : "[TEST AI CHYBA] ") + summary + "\n"));
    PostMessageW(g_win, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(msg));
    ProgressPayload* pp = new ProgressPayload{1, 1, utf8_to_wide(ok ? "AI server připraven" : "Chyba připojení k AI serveru")};
    PostMessageW(g_win, WM_APP_PROGRESS, 0, reinterpret_cast<LPARAM>(pp));
    return 0;
}

DWORD WINAPI worker_thread(LPVOID param) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WorkArgs* args = static_cast<WorkArgs*>(param);

    WorkflowCallbacks cb;
    cb.stop_flag = &g_stop;
    cb.log = [hwnd = args->hwnd](const std::string& msg) {
        PostMessageW(hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(msg))));
    };
    cb.progress = [hwnd = args->hwnd](int cur, int total, const std::string& status) {
        PostMessageW(hwnd, WM_APP_PROGRESS, 0, reinterpret_cast<LPARAM>(new ProgressPayload{cur, total, utf8_to_wide(status)}));
    };
    cb.confirm = [hwnd = args->hwnd](const std::string& title, const std::string& msg) -> bool {
        ConfirmPayload cp{utf8_to_wide(title), utf8_to_wide(msg)};
        return SendMessageW(hwnd, WM_APP_CONFIRM, 0, reinterpret_cast<LPARAM>(&cp)) == IDYES;
    };

    WorkflowSummary* sum = new WorkflowSummary(run_workflow(args->mode, args->root, args->cfg, cb));
    delete args;
    CoUninitialize();
    PostMessageW(g_win, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(sum));
    return 0;
}

void start_workflow(WorkflowMode mode) {
    if (g_busy) return;
    std::wstring raw = get_text(g_path);
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'"')) raw.erase(raw.begin());
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'"' || raw.back() == L'\\')) raw.pop_back();
    if (raw.size() == 2 && raw[1] == L':') raw.push_back(L'\\');

    DWORD attr = raw.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(win_long_path(raw).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        MessageBoxW(g_win,
            tr(g_lang_cur, L"Please select an existing photo folder.", L"Vyber prosím existující složku s fotkami.", L"Selecciona una carpeta de fotos existente.", L"Выберите существующую папку с фотографиями.", L"写真フォルダーを選択してください。"),
            tr(g_lang_cur, L"Folder not found", L"Chybí složka", L"No se encontró la carpeta", L"Папка не найдена", L"フォルダーが見つかりません"),
            MB_OK | MB_ICONWARNING);
        return;
    }

    AppConfig cfg = read_config_from_ui();
    cfg.last_folder = wide_to_utf8(raw);
    save_config(cfg);

    if (mode == WorkflowMode::CustomFilter && trim(cfg.custom_prompt).empty()) {
        MessageBoxW(g_win,
            tr(g_lang_cur, L"Enter a condition for the custom AI filter first (for example, \"photos with a dog or cat\").", L"Zadej nejprve text podmínky pro vlastní AI filtr (např. \"fotky se psem nebo kočkou\").", L"Primero introduce una condición para el filtro de IA (por ejemplo, \"fotos con un perro o un gato\").", L"Сначала задайте условие для пользовательского фильтра ИИ (например, «фото с собакой или кошкой»).", L"カスタム AI フィルターの条件を入力してください（例:「犬や猫の写真」）。"),
            tr(g_lang_cur, L"Custom AI filter", L"Vlastní AI filtr", L"Filtro de IA personalizado", L"Пользовательский фильтр ИИ", L"カスタム AI フィルター"),
            MB_OK | MB_ICONINFORMATION);
        SetFocus(g_custom);
        return;
    }

    SetWindowTextW(g_log, L"");
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 100);
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    InterlockedExchange(&g_stop, 0);
    set_busy(true);

    auto* args = new WorkArgs{g_win, mode, raw, cfg};
    HANDLE th = CreateThread(nullptr, 0, worker_thread, args, 0, nullptr);
    if (th) CloseHandle(th);
}

void create_fonts() {
    g_font = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_font_bold = CreateFontW(-S(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_font_mono = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
}

LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_win = h;
            g_dpi = GetDpiForWindow(h);
            if (!g_dpi) g_dpi = 96;
            create_fonts();

            g_gb_folder = mk(L"BUTTON", L"Složka s fotkami (lze sem i přetáhnout)", BS_GROUPBOX, 0, 0, g_font_bold);
            g_lbl_path = mk(L"STATIC", L"Složka:", 0, 0, 0);
            g_path = mk(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_PATH);
            g_btn_browse = mk(L"BUTTON", L"Procházet…", 0, 0, ID_BROWSE);
            g_btn_opendir = mk(L"BUTTON", L"Otevřít", 0, 0, ID_OPEN_DIR);
            g_chk_sub = mk(L"BUTTON", L"Zahrnout podsložky", BS_AUTOCHECKBOX, 0, ID_CHK_SUB);
            g_chk_dry = mk(L"BUTTON", L"Zkušební režim (jen náhled, nepřesouvat)", BS_AUTOCHECKBOX, 0, ID_CHK_DRY);
            g_chk_gen_reports = mk(L"BUTTON", L"Generovat HTML/CSV reporty", BS_AUTOCHECKBOX, 0, ID_CHK_GEN_REPORTS);
            g_chk_open_html = mk(L"BUTTON", L"Otevřít HTML galerii po dokončení", BS_AUTOCHECKBOX, 0, ID_CHK_OPEN_HTML);

            g_gb_ai = mk(L"BUTTON", L"Lokální AI server (OpenAI kompatibilní — LM Studio, Ollama, llama.cpp)", BS_GROUPBOX, 0, 0, g_font_bold);
            g_lbl_preset = mk(L"STATIC", L"Server:", 0, 0, 0);
            g_ai_preset = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_AI_PRESET);
            SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"LM Studio (1234)"));
            SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ollama (11434)"));
            SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"llama.cpp (8080)"));
            SendMessageW(g_ai_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Vlastní URL"));

            g_lbl_url = mk(L"STATIC", L"URL:", 0, 0, 0);
            g_ai_url = mk(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_AI_URL);
            g_lbl_key = mk(L"STATIC", L"API klíč:", 0, 0, 0);
            g_ai_key = mk(L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, ID_AI_KEY);

            g_lbl_model = mk(L"STATIC", L"Model:", 0, 0, 0);
            g_ai_model = mk(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, 0, ID_AI_MODEL);
            g_btn_fetch = mk(L"BUTTON", L"Načíst modely", 0, 0, ID_AI_FETCH);
            g_btn_test = mk(L"BUTTON", L"Test AI", 0, 0, ID_AI_TEST);

            g_lbl_res = mk(L"STATIC", L"Rozlišení AI:", 0, 0, 0);
            g_ai_res = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_AI_RES);
            SendMessageW(g_ai_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"512 px"));
            SendMessageW(g_ai_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"768 px"));
            SendMessageW(g_ai_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1024 px"));
            SendMessageW(g_ai_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1280 px"));

            g_lbl_conf = mk(L"STATIC", L"Min. jistota (%):", 0, 0, 0);
            g_ai_conf = mk(L"EDIT", L"70", ES_NUMBER | ES_CENTER, WS_EX_CLIENTEDGE, ID_AI_CONF);

            g_lbl_sens = mk(L"STATIC", L"Citlivost:", 0, 0, 0);
            g_sens = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_SENS);
            SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Přísná (méně)"));
            SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Vyvážená"));
            SendMessageW(g_sens, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Citlivější"));

            g_lbl_lang = mk(L"STATIC", L"Jazyk:", 0, 0, 0);
            g_lang = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_LANG);
            SendMessageW(g_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Čeština (CZ)"));
            SendMessageW(g_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English (EN)"));
            SendMessageW(g_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Español (ES)"));
            SendMessageW(g_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Русский (RU)"));
            SendMessageW(g_lang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"日本語 (JA)"));

            g_chk_ai_verify = mk(L"BUTTON", L"Hybridní AI ověření (rozmazání 2 výřezy, expozice, podobné, nejlepší)", BS_AUTOCHECKBOX, 0, ID_CHK_AI_VERIFY);
            g_chk_no_think = mk(L"BUTTON", L"Vypnout thinking režim (rychlejší)", BS_AUTOCHECKBOX, 0, ID_CHK_NO_THINK);

            g_gb_actions = mk(L"BUTTON", L"Akce filtrování a třídění", BS_GROUPBOX, 0, 0, g_font_bold);
            g_btn_exact    = mk(L"BUTTON", L"Přesné duplikáty", 0, 0, ID_BTN_EXACT);
            g_btn_similar  = mk(L"BUTTON", L"Podobné fotky", 0, 0, ID_BTN_SIMILAR);
            g_btn_blur     = mk(L"BUTTON", L"Rozmazané fotky", 0, 0, ID_BTN_BLUR);
            g_btn_exposure = mk(L"BUTTON", L"Expozice", 0, 0, ID_BTN_EXPOSURE);
            g_btn_best     = mk(L"BUTTON", L"Vybrat nejlepší", 0, 0, ID_BTN_BEST);

            g_btn_classify = mk(L"BUTTON", L"Třídit (text + téma)", 0, 0, ID_BTN_CLASSIFY);
            g_btn_macro    = mk(L"BUTTON", L"Makro série", 0, 0, ID_BTN_MACRO);
            g_btn_pano     = mk(L"BUTTON", L"Panorama", 0, 0, ID_BTN_PANO);
            g_btn_hdr      = mk(L"BUTTON", L"HDR série", 0, 0, ID_BTN_HDR);
            g_lbl_hdr      = mk(L"STATIC", L"HDR:", 0, 0, 0);
            g_hdr_count    = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_HDR_COUNT);
            SendMessageW(g_hdr_count, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto"));
            SendMessageW(g_hdr_count, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3"));
            SendMessageW(g_hdr_count, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5"));
            SendMessageW(g_hdr_count, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"7"));

            g_lbl_cats = mk(L"STATIC", L"Kategorie (CSV):", 0, 0, 0);
            g_cats = mk(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_CATEGORIES);

            g_lbl_custom = mk(L"STATIC", L"Vlastní AI filtr:", 0, 0, 0);
            g_custom = mk(L"EDIT", L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_CUSTOM_PROMPT);
            g_btn_custom = mk(L"BUTTON", L"Filtrovat podle popisu", 0, 0, ID_BTN_CUSTOM, g_font_bold);

            g_progress = mk(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, ID_PROGRESS);
            g_status = mk(L"STATIC", L"Připraveno — vyber složku nebo ji přetáhni do okna.", 0, 0, ID_STATUS);
            g_btn_stop = mk(L"BUTTON", L"Zastavit", 0, 0, ID_BTN_STOP);
            g_btn_undo = mk(L"BUTTON", L"Vrátit přesuny (Undo)", 0, 0, ID_BTN_UNDO);
            g_btn_html = mk(L"BUTTON", L"Otevřít HTML náhled", 0, 0, ID_BTN_HTML);
            g_btn_clear = mk(L"BUTTON", L"Vyčistit log", 0, 0, ID_BTN_CLEAR);

            g_log = mk(L"EDIT", L"", WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE, ID_LOG, g_font_mono);
            SendMessageW(g_log, EM_SETLIMITTEXT, 0x7ffffffe, 0);

            AppConfig cfg = load_config();
            apply_config_to_ui(cfg);

            int argc = 0;
            wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
            if (argv && argc > 1) SetWindowTextW(g_path, argv[1]);
            if (argv) LocalFree(argv);

            set_startup_banner(g_lang_cur);

            set_busy(false);
            RECT rc{};
            GetClientRect(h, &rc);
            layout_controls(rc.right, rc.bottom);
            return 0;
        }
        case WM_SIZE:
            layout_controls(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = S(920);
            mmi->ptMinTrackSize.y = S(640);
            return 0;
        }
        case WM_DROPFILES: {
            wchar_t buf[MAX_PATH * 2] = {0};
            if (DragQueryFileW(reinterpret_cast<HDROP>(wp), 0, buf, MAX_PATH * 2)) {
                DWORD at = GetFileAttributesW(win_long_path(buf).c_str());
                if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                    SetWindowTextW(g_path, buf);
                } else {
                    std::wstring p = buf;
                    size_t sl = p.find_last_of(L"\\/");
                    if (sl != std::wstring::npos) SetWindowTextW(g_path, p.substr(0, sl).c_str());
                }
            }
            DragFinish(reinterpret_cast<HDROP>(wp));
            return 0;
        }
        case WM_APP_LOG: {
            auto* s = reinterpret_cast<std::wstring*>(lp);
            if (s) { append_log(*s); delete s; }
            return 0;
        }
        case WM_APP_PROGRESS: {
            auto* p = reinterpret_cast<ProgressPayload*>(lp);
            if (p) {
                int pct = (p->total > 0) ? std::clamp(p->cur * 100 / p->total, 0, 100) : 0;
                SendMessageW(g_progress, PBM_SETPOS, pct, 0);
                SetWindowTextW(g_status, p->text.c_str());
                delete p;
            }
            return 0;
        }
        case WM_APP_CONFIRM: {
            auto* cp = reinterpret_cast<ConfirmPayload*>(lp);
            return MessageBoxW(h, cp->message.c_str(), cp->title.c_str(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        }
        case WM_APP_MODELS: {
            auto* mp = reinterpret_cast<ModelsPayload*>(lp);
            if (mp) {
                if (mp->ok) {
                    std::string prev = wide_to_utf8(get_text(g_ai_model));
                    SendMessageW(g_ai_model, CB_RESETCONTENT, 0, 0);
                    int best_idx = 0;
                    for (size_t i = 0; i < mp->models.size(); ++i) {
                        SendMessageW(g_ai_model, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(utf8_to_wide(mp->models[i]).c_str()));
                        if (!prev.empty() && mp->models[i] == prev) best_idx = static_cast<int>(i);
                        else if (prev.empty() && best_idx == 0 && looks_like_vision_model(mp->models[i])) best_idx = static_cast<int>(i);
                    }
                    SendMessageW(g_ai_model, CB_SETCURSEL, best_idx, 0);
                    append_log_utf8("[AI] " + mp->msg_cz + "\n");
                } else {
                    append_log_utf8("[AI CHYBA] " + mp->msg_cz + "\n");
                }
                SetWindowTextW(g_status, utf8_to_wide(mp->msg_cz).c_str());
                delete mp;
            }
            return 0;
        }
        case WM_APP_DONE: {
            auto* sum = reinterpret_cast<WorkflowSummary*>(lp);
            if (sum) {
                if (!sum->html_report_path.empty()) g_last_html = sum->html_report_path;
                bool open_html = (SendMessageW(g_chk_open_html, BM_GETCHECK, 0, 0) == BST_CHECKED);
                set_busy(false);
                if (open_html && !sum->html_report_path.empty() && !sum->stopped) {
                    ShellExecuteW(h, L"open", sum->html_report_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                delete sum;
            } else {
                set_busy(false);
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            if (id == ID_AI_PRESET && code == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessageW(g_ai_preset, CB_GETCURSEL, 0, 0));
                if (sel == 0) SetWindowTextW(g_ai_url, L"http://127.0.0.1:1234");
                else if (sel == 1) SetWindowTextW(g_ai_url, L"http://127.0.0.1:11434");
                else if (sel == 2) SetWindowTextW(g_ai_url, L"http://127.0.0.1:8080");
                return 0;
            }
            if (id == ID_LANG && code == CBN_SELCHANGE) {
                int sel = std::clamp(static_cast<int>(SendMessageW(g_lang, CB_GETCURSEL, 0, 0)), 0, 4);
                apply_language_ui(sel);
                AppConfig cfg = read_config_from_ui();
                save_config(cfg);
                return 0;
            }
            if (code != BN_CLICKED) break;

            switch (id) {
                case ID_CHK_GEN_REPORTS: {
                    bool gen_rep = (SendMessageW(g_chk_gen_reports, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    EnableWindow(g_chk_open_html, !g_busy && gen_rep);
                    AppConfig cfg = read_config_from_ui();
                    save_config(cfg);
                    return 0;
                }
                case ID_BROWSE: {
                    std::wstring picked = pick_folder_modern(h, get_text(g_path));
                    if (!picked.empty()) SetWindowTextW(g_path, picked.c_str());
                    return 0;
                }
                case ID_OPEN_DIR: {
                    std::wstring p = get_text(g_path);
                    if (!p.empty()) ShellExecuteW(h, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }
                case ID_AI_FETCH: {
                    auto cfg = read_config_from_ui();
                    save_config(cfg);
                    auto* ep = new AiEndpoint{cfg.server_url, cfg.api_key, cfg.model, 15, cfg.disable_thinking, 320, cfg.jpeg_max_side, 85};
                    SetWindowTextW(g_status, tr(g_lang_cur, L"Loading model list…", L"Načítám seznam modelů…", L"Cargando la lista de modelos…", L"Загрузка списка моделей…", L"モデル一覧を読み込み中…"));
                    HANDLE th = CreateThread(nullptr, 0, fetch_models_thread, ep, 0, nullptr);
                    if (th) CloseHandle(th);
                    return 0;
                }
                case ID_AI_TEST: {
                    auto cfg = read_config_from_ui();
                    save_config(cfg);
                    auto* ep = new AiEndpoint{cfg.server_url, cfg.api_key, cfg.model, 15, cfg.disable_thinking, 320, cfg.jpeg_max_side, 85};
                    SetWindowTextW(g_status, tr(g_lang_cur, L"Testing connection to AI server…", L"Testuji spojení s AI serverem…", L"Comprobando la conexión con el servidor de IA…", L"Проверка подключения к серверу ИИ…", L"AI サーバーへの接続をテスト中…"));
                    HANDLE th = CreateThread(nullptr, 0, test_ai_thread, ep, 0, nullptr);
                    if (th) CloseHandle(th);
                    return 0;
                }
                case ID_BTN_EXACT:    start_workflow(WorkflowMode::ExactDuplicates); return 0;
                case ID_BTN_SIMILAR:  start_workflow(WorkflowMode::SimilarPhotos); return 0;
                case ID_BTN_BLUR:     start_workflow(WorkflowMode::BlurFilter); return 0;
                case ID_BTN_EXPOSURE: start_workflow(WorkflowMode::ExposureFilter); return 0;
                case ID_BTN_BEST:     start_workflow(WorkflowMode::PickBest); return 0;
                case ID_BTN_CLASSIFY: start_workflow(WorkflowMode::Classify); return 0;
                case ID_BTN_MACRO:    start_workflow(WorkflowMode::MacroSeries); return 0;
                case ID_BTN_PANO:     start_workflow(WorkflowMode::PanoramaSeries); return 0;
                case ID_BTN_HDR:      start_workflow(WorkflowMode::HdrSeries); return 0;
                case ID_BTN_CUSTOM:   start_workflow(WorkflowMode::CustomFilter); return 0;
                case ID_BTN_STOP:
                    InterlockedExchange(&g_stop, 1);
                    SetWindowTextW(g_status, tr(g_lang_cur, L"Stopping…", L"Zastavuji…", L"Deteniendo…", L"Остановка…", L"停止中…"));
                    return 0;
                case ID_BTN_UNDO: {
                    std::wstring root = get_text(g_path);
                    while (!root.empty() && root.back() == L'\\') root.pop_back();
                    if (root.empty()) {
                        MessageBoxW(h,
                            tr(g_lang_cur, L"Select a folder first.", L"Nejprve vyber složku.", L"Primero selecciona una carpeta.", L"Сначала выберите папку.", L"先にフォルダーを選択してください。"),
                            tr(g_lang_cur, L"Undo moves", L"Vrátit přesuny", L"Deshacer movimientos", L"Отмена перемещений", L"移動を元に戻す"),
                            MB_OK | MB_ICONINFORMATION);
                        return 0;
                    }
                    if (MessageBoxW(h,
                            tr(g_lang_cur, L"Restore files from the last session back to their original locations?", L"Vrátit soubory z poslední relace zpět na původní místa?", L"¿Restaurar los archivos de la última sesión a sus ubicaciones originales?", L"Восстановить файлы последнего сеанса в исходные папки?", L"前回のセッションのファイルを元の場所に戻しますか？"),
                            tr(g_lang_cur, L"Confirm Undo", L"Potvrzení Undo", L"Confirmar deshacer", L"Подтвердить отмену", L"元に戻すの確認"),
                            MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        std::string summary;
                        undo_last_session(root, summary);
                        append_log_utf8("[UNDO] " + summary + "\n");
                        SetWindowTextW(g_status, utf8_to_wide(summary).c_str());
                    }
                    return 0;
                }
                case ID_BTN_HTML:
                    if (!g_last_html.empty()) ShellExecuteW(h, L"open", g_last_html.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                case ID_BTN_CLEAR:
                    SetWindowTextW(g_log, L"");
                    return 0;
            }
            break;
        }
        case WM_CLOSE: {
            auto cfg = read_config_from_ui();
            save_config(cfg);
            if (g_busy) {
                if (MessageBoxW(h,
                        tr(g_lang_cur, L"A task is still running. Really exit?", L"Úloha ještě běží. Opravdu ukončit program?", L"Hay una tarea en curso. ¿Seguro que quieres salir?", L"Задача еще выполняется. Действительно выйти?", L"処理中です。本当に終了しますか？"),
                        tr(g_lang_cur, L"Exit", L"Ukončení", L"Salir", L"Выход", L"終了"),
                        MB_YESNO | MB_ICONWARNING) != IDYES)
                    return 0;
                InterlockedExchange(&g_stop, 1);
            }
            DestroyWindow(h);
            return 0;
        }
        case WM_DESTROY:
            if (g_font) DeleteObject(g_font);
            if (g_font_bold) DeleteObject(g_font_bold);
            if (g_font_mono) DeleteObject(g_font_mono);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hi;
    wc.lpszClassName = L"FotoFiltrAIWnd";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    UINT dpi = GetDpiForSystem();
    if (!dpi) dpi = 96;
    int w = MulDiv(1000, static_cast<int>(dpi), 96);
    int h = MulDiv(740, static_cast<int>(dpi), 96);

    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        L"FotoFiltrAIWnd",
        L"FotoFiltr AI v2.3 — Filtrování fotek s lokální AI",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        nullptr, nullptr, hi, nullptr);

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
