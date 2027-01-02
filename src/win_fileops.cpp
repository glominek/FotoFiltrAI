#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "win_fileops.hpp"
#include "core_json.hpp"
#include "win_imaging.hpp"
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <set>
#include <shlobj.h>
#include <sstream>

namespace ff {

namespace {

std::wstring get_basename(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring get_dirname(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : path.substr(0, pos);
}

void split_stem_ext(const std::wstring& name, std::wstring& stem, std::wstring& ext) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) {
        stem = name;
        ext.clear();
    } else {
        stem = name.substr(0, dot);
        ext = name.substr(dot);
    }
}

void ensure_dir_recursive(const std::wstring& dir) {
    if (dir.empty()) return;
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
}

std::string to_file_url(const std::string& win_path_utf8) {
    std::string p = win_path_utf8;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string out = "file:///";
    for (unsigned char c : p) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '/' || c == ':' || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else {
            char hex[4];
            std::snprintf(hex, sizeof(hex), "%%%02X", c);
            out += hex;
        }
    }
    return out;
}

void append_journal_jsonl(const std::wstring& root, const std::string& session_id,
                          const std::string& mode_name, const std::wstring& src, const std::wstring& dst)
{
    std::wstring lp = win_long_path(root + L"\\_FotoFiltr_log.jsonl");
    HANDLE h = CreateFileW(lp.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string line = "{\"session\":" + json_quote(session_id) +
                       ",\"mode\":" + json_quote(mode_name) +
                       ",\"src\":" + json_quote(wide_to_utf8(src)) +
                       ",\"dst\":" + json_quote(wide_to_utf8(dst)) + "}\n";
    DWORD written = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(h);
}

void scan_dir_impl(const std::wstring& dir, bool recursive, std::vector<MediaFile>& out, int& errs, volatile LONG* stop_flag) {
    if (stop_flag && *stop_flag) return;
    std::wstring pattern = win_long_path(dir + L"\\*");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) { ++errs; return; }
    do {
        if (stop_flag && *stop_flag) break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) continue;
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;

        std::wstring full = dir + L"\\" + fd.cFileName;
        if (is_dir) {
            if (is_output_folder_name(fd.cFileName)) continue;
            if (recursive) scan_dir_impl(full, true, out, errs, stop_flag);
            continue;
        }
        ULONGLONG sz = (static_cast<ULONGLONG>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (sz == 0 || !is_supported_media(full)) continue;
        MediaFile mf;
        mf.path = std::move(full);
        mf.size = sz;
        mf.write_time = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        out.push_back(std::move(mf));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void try_remove_empty_parents(const std::wstring& dir, const std::wstring& stop_root) {
    std::wstring cur = dir;
    while (!cur.empty() && _wcsicmp(cur.c_str(), stop_root.c_str()) != 0 && cur.size() > stop_root.size()) {
        std::wstring lp = win_long_path(cur);
        if (!RemoveDirectoryW(lp.c_str())) break;
        cur = get_dirname(cur);
    }
}

void write_ini_str(const std::wstring& ini, const wchar_t* key, const std::string& val) {
    WritePrivateProfileStringW(L"FotoFiltrAI", key, utf8_to_wide(val).c_str(), ini.c_str());
}

std::string read_ini_str(const std::wstring& ini, const wchar_t* key, const std::string& def) {
    wchar_t buf[2048] = {0};
    std::wstring wdef = utf8_to_wide(def);
    GetPrivateProfileStringW(L"FotoFiltrAI", key, wdef.c_str(), buf, 2047, ini.c_str());
    return wide_to_utf8(buf);
}

int read_ini_int(const std::wstring& ini, const wchar_t* key, int def) {
    return GetPrivateProfileIntW(L"FotoFiltrAI", key, def, ini.c_str());
}

} // namespace

bool is_output_folder_name(const std::wstring& name) {
    static const wchar_t* kSkip[] = {
        L"_Podobne", L"_Roztridene", L"_Rozmazane", L"_Serie",
        L"_Expozice", L"_Horsi", L"_Filtr_AI", L"_Ke_Kontrole",
        L"_Similar", L"_Sorted", L"_Blurry", L"_Series",
        L"_Exposure", L"_Worse", L"_AI_Filter", L"_Review",
        L"_Similares", L"_Desenfocadas", L"_Exposicion", L"_Revision",
        L"_Peores", L"_Clasificadas", L"_Filtro_IA",
        L"_Похожие", L"_Размытые", L"_Экспозиция", L"_На_проверку",
        L"_Худшие", L"_Отсортированные", L"_Фильтр_ИИ", L"_Серии",
        L"_類似写真", L"_ぼけ写真", L"_露出", L"_要確認", L"_低評価",
        L"_分類済み", L"_AIフィルター", L"_シリーズ"
    };
    for (size_t i = 0; i < sizeof(kSkip) / sizeof(kSkip[0]); ++i) {
        if (_wcsicmp(name.c_str(), kSkip[i]) == 0) return true;
    }
    return false;
}

std::vector<MediaFile> scan_media_folder(const std::wstring& root, bool recursive, int& errors_out, volatile LONG* stop_flag) {
    std::vector<MediaFile> out;
    errors_out = 0;
    scan_dir_impl(root, recursive, out, errors_out, stop_flag);
    return out;
}

std::string make_session_id() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool move_to_subdir(
    MoveJournal& journal,
    const std::wstring& subdir,
    const std::wstring& src_path,
    const std::string& action_label,
    const std::string& score_text,
    const std::string& reason,
    int confidence,
    bool is_review)
{
    std::wstring base = get_basename(src_path);
    std::wstring stem, ext;
    split_stem_ext(base, stem, ext);
    std::wstring target_dir = journal.root + L"\\" + subdir;
    std::wstring dst_path = target_dir + L"\\" + base;

    if (journal.dry_run) {
        ReportEntry e;
        e.status = is_review ? "review" : "dry_move";
        e.action = action_label;
        e.filename = wide_to_utf8(base);
        e.src_path = wide_to_utf8(src_path);
        e.dst_path = wide_to_utf8(dst_path);
        e.score_text = score_text;
        e.reason = reason;
        e.confidence = confidence;
        journal.entries.push_back(std::move(e));
        if (is_review) ++journal.review_count;
        else ++journal.moved_count;
        return true;
    }

    ensure_dir_recursive(target_dir);
    std::wstring lp_src = win_long_path(src_path);
    for (int i = 1; i < 1000; ++i) {
        std::wstring cand = (i == 1)
            ? (target_dir + L"\\" + base)
            : (target_dir + L"\\" + stem + L"_" + std::to_wstring(i) + ext);
        std::wstring lp_dst = win_long_path(cand);
        if (GetFileAttributesW(lp_dst.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        if (MoveFileW(lp_src.c_str(), lp_dst.c_str())) {
            append_journal_jsonl(journal.root, journal.session_id, journal.mode_name, src_path, cand);
            ReportEntry e;
            e.status = is_review ? "review" : "moved";
            e.action = action_label;
            e.filename = wide_to_utf8(base);
            e.src_path = wide_to_utf8(src_path);
            e.dst_path = wide_to_utf8(cand);
            e.score_text = score_text;
            e.reason = reason;
            e.confidence = confidence;
            journal.entries.push_back(std::move(e));
            if (is_review) ++journal.review_count;
            else ++journal.moved_count;
            return true;
        }
        break;
    }
    record_report_only(journal, "error", action_label, src_path, score_text, "Nepodařilo se přesunout soubor", confidence);
    return false;
}

void record_report_only(
    MoveJournal& journal,
    const std::string& status,
    const std::string& action_label,
    const std::wstring& src_path,
    const std::string& score_text,
    const std::string& reason,
    int confidence)
{
    ReportEntry e;
    e.status = status;
    e.action = action_label;
    e.filename = wide_to_utf8(get_basename(src_path));
    e.src_path = wide_to_utf8(src_path);
    e.score_text = score_text;
    e.reason = reason;
    e.confidence = confidence;
    journal.entries.push_back(std::move(e));
    if (status == "error") ++journal.error_count;
    else if (status == "review") ++journal.review_count;
    else ++journal.kept_count;
}

bool write_reports(const MoveJournal& journal, std::wstring* html_path_out) {
    if (journal.entries.empty()) return false;
    bool en = (journal.language != 0);

    // 1. Write UTF-8 BOM CSV report (timestamped so older reports are never overwritten)
    std::wstring suffix = utf8_to_wide("_" + journal.session_id + "_" + sanitize_folder_name(journal.mode_name, "run"));
    std::wstring csv_path = journal.root + (en ? L"\\_FotoFiltr_report" : L"\\_FotoFiltr_report") + suffix + L".csv";
    {
        std::wstring lp = win_long_path(csv_path);
        HANDLE h = CreateFileW(lp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            std::string csv = en
                ? "\xEF\xBB\xBFStatus;Action;File;Score;Confidence %;Reason;Source path;New path\r\n"
                : "\xEF\xBB\xBFStav;Akce;Soubor;Skóre;Jistota %;Důvod;Původní cesta;Nová cesta\r\n";
            for (const auto& e : journal.entries) {
                csv += csv_escape(e.status) + ";" +
                       csv_escape(e.action) + ";" +
                       csv_escape(e.filename) + ";" +
                       csv_escape(e.score_text) + ";" +
                       (e.confidence >= 0 ? std::to_string(e.confidence) : "") + ";" +
                       csv_escape(e.reason) + ";" +
                       csv_escape(e.src_path) + ";" +
                       csv_escape(e.dst_path) + "\r\n";
            }
            DWORD w = 0;
            WriteFile(h, csv.data(), static_cast<DWORD>(csv.size()), &w, nullptr);
            CloseHandle(h);
        }
    }

    // 2. Write self-contained dark-mode HTML visual gallery (timestamped)
    std::wstring html_path = journal.root + (en ? L"\\_FotoFiltr_gallery" : L"\\_FotoFiltr_galerie") + suffix + L".html";
    {
        std::string html;
        html.reserve(8192 + journal.entries.size() * 600);
        html += std::string("<!DOCTYPE html><html lang='") + (en ? "en" : "cs") + "'><head><meta charset='UTF-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<title>FotoFiltr AI — " + (en ? "Overview" : "Přehled") + " (" + html_escape(journal.mode_name) + ")</title>"
                "<style>"
                ":root{--bg:#0f1117;--card:#181c26;--border:#272d3d;--text:#e6e9f2;--muted:#8f98ad;--accent:#5b8cff;--ok:#3ecf8e;--warn:#f5a623;--err:#ef5350;}"
                "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font-family:'Segoe UI',system-ui,sans-serif;padding:20px;}"
                "h1{margin:0 0 6px;font-size:22px}.sub{color:var(--muted);font-size:13px;margin-bottom:16px}"
                ".bar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-bottom:18px;}"
                "button{background:var(--card);color:var(--text);border:1px solid var(--border);padding:7px 14px;border-radius:8px;cursor:pointer;font-size:13px}"
                "button.active{background:var(--accent);border-color:var(--accent);color:#fff}"
                "input{background:var(--card);color:var(--text);border:1px solid var(--border);padding:7px 12px;border-radius:8px;font-size:13px;min-width:220px}"
                ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(240px,1fr));gap:14px}"
                ".card{background:var(--card);border:1px solid var(--border);border-radius:12px;overflow:hidden;display:flex;flex-direction:column}"
                ".thumb{width:100%;height:170px;object-fit:cover;background:#0a0c10;display:block}"
                ".body{padding:10px 12px;font-size:12px;display:flex;flex-direction:column;gap:4px}"
                ".name{font-weight:600;word-break:break-all;font-size:13px}"
                ".badge{display:inline-block;padding:2px 8px;border-radius:99px;font-size:11px;font-weight:600;width:fit-content}"
                ".b-moved,.b-dry_move{background:rgba(91,140,255,.18);color:#8fb2ff}"
                ".b-review{background:rgba(245,166,35,.18);color:#ffcb6b}"
                ".b-kept{background:rgba(62,207,142,.18);color:#6ee7b7}"
                ".b-error{background:rgba(239,83,80,.2);color:#ff8a80}"
                ".meta{color:var(--muted)}"
                "a{color:var(--accent);text-decoration:none}a:hover{text-decoration:underline}"
                "</style></head><body>"
                "<h1>FotoFiltr AI — " + html_escape(journal.mode_name) + (journal.dry_run ? (en ? " (DRY RUN)" : " (ZKUŠEBNÍ REŽIM)") : "") + "</h1>"
                "<div class='sub'>" + (en ? "Session: " : "Relace: ") + html_escape(journal.session_id) +
                (en ? " • Moved: <b>" : " • Přesunuto: <b>") + std::to_string(journal.moved_count) + "</b>" +
                (en ? " • Review: <b>" : " • Ke kontrole: <b>") + std::to_string(journal.review_count) + "</b>" +
                (en ? " • Kept: <b>" : " • Ponecháno: <b>") + std::to_string(journal.kept_count) + "</b>" +
                (en ? " • Errors: <b>" : " • Chyby: <b>") + std::to_string(journal.error_count) + "</b></div>"
                "<div class='bar'>"
                "<button class='active' onclick=\"flt('all',this)\">" + (en ? "All (" : "Vše (") + std::to_string(journal.entries.size()) + ")</button>"
                "<button onclick=\"flt('moved',this)\">" + (en ? "Moved (" : "Přesunuto (") + std::to_string(journal.moved_count) + ")</button>"
                "<button onclick=\"flt('review',this)\">" + (en ? "Review (" : "Ke kontrole (") + std::to_string(journal.review_count) + ")</button>"
                "<button onclick=\"flt('kept',this)\">" + (en ? "Kept (" : "Ponecháno (") + std::to_string(journal.kept_count) + ")</button>"
                "<button onclick=\"flt('error',this)\">" + (en ? "Errors (" : "Chyby (") + std::to_string(journal.error_count) + ")</button>"
                "<input id='q' placeholder='" + (en ? "Search name, action, reason…" : "Hledat název, akci, důvod…") + "' oninput='apply()'>"
                "</div><div class='grid' id='grid'>";

        for (const auto& e : journal.entries) {
            std::string img_path = (!e.dst_path.empty() && !journal.dry_run) ? e.dst_path : e.src_path;
            std::string furl = to_file_url(img_path);
            std::string badge_text = (e.status == "moved") ? (en ? "Moved" : "Přesunuto")
                                   : (e.status == "dry_move") ? (en ? "Planned move" : "Plánovaný přesun")
                                   : (e.status == "review") ? (en ? "Review" : "Ke kontrole")
                                   : (e.status == "error") ? (en ? "Error" : "Chyba") : (en ? "Kept" : "Ponecháno");
            std::string grp = (e.status == "dry_move") ? "moved" : e.status;
            std::string search_blob = fold_to_ascii_lower(e.filename + " " + e.action + " " + e.reason + " " + e.score_text);
            html += "<div class='card' data-st='" + grp + "' data-q='" + html_escape(search_blob) + "'>"
                    "<a href='" + html_escape(furl) + "' target='_blank'>"
                    "<img class='thumb' loading='lazy' src='" + html_escape(furl) + "' alt=''></a>"
                    "<div class='body'>"
                    "<span class='badge b-" + e.status + "'>" + badge_text + ": " + html_escape(e.action) + "</span>"
                    "<div class='name'>" + html_escape(e.filename) + "</div>";
            if (!e.score_text.empty() || e.confidence >= 0) {
                html += "<div class='meta'>" + html_escape(e.score_text);
                if (e.confidence >= 0) html += (e.score_text.empty() ? "" : " • ") + std::string(en ? "Conf: " : "Jistota: ") + std::to_string(e.confidence) + "%";
                html += "</div>";
            }
            if (!e.reason.empty()) {
                html += "<div>" + html_escape(e.reason) + "</div>";
            }
            html += "</div></div>";
        }

        html += "</div><script>"
                "let cur='all';"
                "function flt(s,btn){cur=s;document.querySelectorAll('button').forEach(b=>b.classList.remove('active'));btn.classList.add('active');apply();}"
                "function apply(){const q=document.getElementById('q').value.toLowerCase().normalize('NFD').replace(/[\\u0300-\\u036f]/g,'');"
                "document.querySelectorAll('.card').forEach(c=>{"
                "const okS=(cur==='all'||c.dataset.st===cur);"
                "const okQ=(!q||c.dataset.q.includes(q));"
                "c.style.display=(okS&&okQ)?'':'none';});}"
                "</script></body></html>";

        std::wstring lp = win_long_path(html_path);
        HANDLE h = CreateFileW(lp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(h, html.data(), static_cast<DWORD>(html.size()), &w, nullptr);
            CloseHandle(h);
            if (html_path_out) *html_path_out = html_path;
            return true;
        }
    }
    return false;
}

int undo_last_session(const std::wstring& root, std::string& summary_cz) {
    std::wstring log_path = root + L"\\_FotoFiltr_log.jsonl";
    std::wstring lp = win_long_path(log_path);
    HANDLE h = CreateFileW(lp.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        summary_cz = "Nenalezen žádný deník přesunů (_FotoFiltr_log.jsonl).";
        return 0;
    }
    LARGE_INTEGER fsz{};
    GetFileSizeEx(h, &fsz);
    if (fsz.QuadPart <= 0 || fsz.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(h);
        summary_cz = "Deník přesunů je prázdný.";
        return 0;
    }
    std::string data(static_cast<size_t>(fsz.QuadPart), '\0');
    DWORD got = 0;
    ReadFile(h, &data[0], static_cast<DWORD>(data.size()), &got, nullptr);
    CloseHandle(h);
    data.resize(got);

    struct Rec { std::string session, mode, src, dst; };
    std::vector<Rec> all;
    std::istringstream iss(data);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        Json j;
        if (json_parse(line, j) && j.is_obj()) {
            Rec r;
            r.session = j.get("session").as_str();
            r.mode = j.get("mode").as_str();
            r.src = j.get("src").as_str();
            r.dst = j.get("dst").as_str();
            if (!r.session.empty() && !r.src.empty() && !r.dst.empty()) all.push_back(std::move(r));
        }
    }
    if (all.empty()) {
        summary_cz = "V deníku nejsou žádné platné přesuny k vrácení.";
        return 0;
    }

    std::string target_session = all.back().session;
    std::string target_mode = all.back().mode;
    int restored = 0, missing = 0, failed = 0;
    std::set<std::wstring> touched_dirs;

    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        if (it->session != target_session) continue;
        std::wstring dst = utf8_to_wide(it->dst);
        std::wstring src = utf8_to_wide(it->src);
        std::wstring lp_dst = win_long_path(dst);
        std::wstring lp_src = win_long_path(src);
        if (GetFileAttributesW(lp_dst.c_str()) == INVALID_FILE_ATTRIBUTES) {
            ++missing;
            continue;
        }
        ensure_dir_recursive(get_dirname(src));
        if (GetFileAttributesW(lp_src.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ++failed;
            continue;
        }
        if (MoveFileW(lp_dst.c_str(), lp_src.c_str())) {
            ++restored;
            touched_dirs.insert(get_dirname(dst));
        } else {
            ++failed;
        }
    }

    for (const auto& d : touched_dirs) try_remove_empty_parents(d, root);

    // Rewrite remaining sessions back to journal
    HANDLE hw = CreateFileW(lp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hw != INVALID_HANDLE_VALUE) {
        std::string keep;
        for (const auto& r : all) {
            if (r.session == target_session) continue;
            keep += "{\"session\":" + json_quote(r.session) +
                    ",\"mode\":" + json_quote(r.mode) +
                    ",\"src\":" + json_quote(r.src) +
                    ",\"dst\":" + json_quote(r.dst) + "}\n";
        }
        DWORD w = 0;
        if (!keep.empty()) WriteFile(hw, keep.data(), static_cast<DWORD>(keep.size()), &w, nullptr);
        CloseHandle(hw);
    }

    summary_cz = "Vrácena relace " + target_session + " (" + target_mode + "): " +
                 std::to_string(restored) + " souborů obnoveno" +
                 (missing ? (", " + std::to_string(missing) + " chybělo") : "") +
                 (failed ? (", " + std::to_string(failed) + " selhalo") : "") + ".";
    return restored;
}

std::wstring get_config_path() {
    wchar_t exe[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = get_dirname(exe);
    return dir + L"\\FotoFiltrAI.ini";
}

AppConfig load_config() {
    AppConfig c;
    std::wstring ini = get_config_path();
    c.server_url = read_ini_str(ini, L"ServerUrl", c.server_url);
    c.api_key = read_ini_str(ini, L"ApiKey", c.api_key);
    c.model = read_ini_str(ini, L"Model", c.model);
    c.categories = read_ini_str(ini, L"Categories", c.categories);
    c.custom_prompt = read_ini_str(ini, L"CustomPrompt", c.custom_prompt);
    c.last_folder = read_ini_str(ini, L"LastFolder", c.last_folder);
    c.ai_preset = read_ini_int(ini, L"AiPreset", c.ai_preset);
    c.jpeg_max_side = std::clamp(read_ini_int(ini, L"JpegMaxSide", c.jpeg_max_side), 384, 2048);
    c.min_confidence = std::clamp(read_ini_int(ini, L"MinConfidence", c.min_confidence), 0, 100);
    c.sensitivity = std::clamp(read_ini_int(ini, L"Sensitivity", c.sensitivity), 0, 2);
    c.hdr_count = std::clamp(read_ini_int(ini, L"HdrCount", c.hdr_count), 0, 3);
    c.include_subfolders = read_ini_int(ini, L"IncludeSubfolders", 1) != 0;
    c.dry_run = read_ini_int(ini, L"DryRun", 0) != 0;
    c.use_ai_verify = read_ini_int(ini, L"UseAiVerify", 1) != 0;
    c.disable_thinking = read_ini_int(ini, L"DisableThinking", 1) != 0;
    c.open_html_after = read_ini_int(ini, L"OpenHtmlAfter", 1) != 0;
    c.generate_reports = read_ini_int(ini, L"GenerateReports", 1) != 0;
    c.language = std::clamp(read_ini_int(ini, L"Language", 1), 0, 4);
    return c;
}

void save_config(const AppConfig& c) {
    std::wstring ini = get_config_path();
    write_ini_str(ini, L"ServerUrl", c.server_url);
    write_ini_str(ini, L"ApiKey", c.api_key);
    write_ini_str(ini, L"Model", c.model);
    write_ini_str(ini, L"Categories", c.categories);
    write_ini_str(ini, L"CustomPrompt", c.custom_prompt);
    write_ini_str(ini, L"LastFolder", c.last_folder);
    write_ini_str(ini, L"AiPreset", std::to_string(c.ai_preset));
    write_ini_str(ini, L"JpegMaxSide", std::to_string(c.jpeg_max_side));
    write_ini_str(ini, L"MinConfidence", std::to_string(c.min_confidence));
    write_ini_str(ini, L"Sensitivity", std::to_string(c.sensitivity));
    write_ini_str(ini, L"HdrCount", std::to_string(c.hdr_count));
    write_ini_str(ini, L"IncludeSubfolders", c.include_subfolders ? "1" : "0");
    write_ini_str(ini, L"DryRun", c.dry_run ? "1" : "0");
    write_ini_str(ini, L"UseAiVerify", c.use_ai_verify ? "1" : "0");
    write_ini_str(ini, L"DisableThinking", c.disable_thinking ? "1" : "0");
    write_ini_str(ini, L"OpenHtmlAfter", c.open_html_after ? "1" : "0");
    write_ini_str(ini, L"GenerateReports", c.generate_reports ? "1" : "0");
    write_ini_str(ini, L"Language", std::to_string(c.language));
}

} // namespace ff
