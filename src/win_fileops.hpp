#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace ff {

struct MediaFile {
    std::wstring path;
    ULONGLONG size = 0;
    ULONGLONG write_time = 0;
    uint8_t sha256[32] = {0};
    bool hash_ok = false;
};

struct ReportEntry {
    std::string status;     // "moved" | "review" | "kept" | "error" | "dry_move"
    std::string action;     // human-readable Czech label e.g. "rozmazane", "s_textem/dokumenty"
    std::string filename;
    std::string src_path;
    std::string dst_path;
    std::string score_text; // e.g. "ostrost 14.2" or "jistota 92%"
    std::string reason;
    int confidence = -1;
};

struct MoveJournal {
    std::wstring root;
    std::string session_id;
    std::string mode_name;
    bool dry_run = false;
    int language = 1; // 0 = CZ, 1 = EN, 2 = ES, 3 = RU, 4 = JA
    std::vector<ReportEntry> entries;
    int moved_count = 0;
    int review_count = 0;
    int kept_count = 0;
    int error_count = 0;
};

struct AppConfig {
    std::string server_url = "http://127.0.0.1:1234";
    std::string api_key;
    std::string model;
    std::string categories = "people, animals, nature, city, food, vehicles, documents, screenshots, other";
    std::string custom_prompt = "photos with a dog or cat";
    std::string last_folder;
    int ai_preset = 0;      // 0=LM Studio, 1=Ollama, 2=llama.cpp, 3=Vlastní
    int jpeg_max_side = 768;
    int min_confidence = 70;
    int sensitivity = 1;    // 0=Přísná, 1=Vyvážená, 2=Citlivější
    int hdr_count = 0;      // 0=Auto, 1=3, 2=5, 3=7
    bool include_subfolders = true;
    bool dry_run = false;
    bool use_ai_verify = true;
    bool disable_thinking = true;
    bool open_html_after = true;
    bool generate_reports = true;
    int language = 1;       // 0=Czech, 1=English, 2=Spanish, 3=Russian, 4=Japanese
};

// Returns true if folder name is one of our generated output folders.
bool is_output_folder_name(const std::wstring& name);

// Scan directory for supported photo/video files.
std::vector<MediaFile> scan_media_folder(const std::wstring& root, bool recursive, int& errors_out, volatile LONG* stop_flag = nullptr);

// Move src into root\subdir without overwriting; records entry in journal & _FotoFiltr_log.jsonl.
// If journal.dry_run is true, does NOT move file on disk, only records planned move.
bool move_to_subdir(
    MoveJournal& journal,
    const std::wstring& subdir,
    const std::wstring& src_path,
    const std::string& action_label,
    const std::string& score_text,
    const std::string& reason,
    int confidence = -1,
    bool is_review = false);

// Record a kept / skipped / error item in report.
void record_report_only(
    MoveJournal& journal,
    const std::string& status,
    const std::string& action_label,
    const std::wstring& src_path,
    const std::string& score_text,
    const std::string& reason,
    int confidence = -1);

// Write CSV (UTF-8 BOM) and dark-mode interactive HTML gallery into root.
bool write_reports(const MoveJournal& journal, std::wstring* html_path_out = nullptr);

// Undo moves from the latest session in root\_FotoFiltr_log.jsonl.
// Returns count of restored files; fills summary_cz.
int undo_last_session(const std::wstring& root, std::string& summary_cz);

// Return path to FotoFiltrAI.ini beside the executable.
std::wstring get_config_path();
AppConfig load_config();
void save_config(const AppConfig& cfg);

// Generate timestamp string like "20261226_174500".
std::string make_session_id();

} // namespace ff
