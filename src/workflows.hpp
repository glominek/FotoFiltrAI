#pragma once
#include "core_vision.hpp"
#include "win_fileops.hpp"
#include "win_http.hpp"
#include <functional>
#include <string>
#include <windows.h>

namespace ff {

enum class WorkflowMode {
    ExactDuplicates = 0,
    SimilarPhotos,
    BlurFilter,
    ExposureFilter,
    PickBest,
    Classify,
    CustomFilter,
    MacroSeries,
    PanoramaSeries,
    HdrSeries
};

struct WorkflowCallbacks {
    // Log a UTF-8 message line (thread-safe via PostMessage in GUI)
    std::function<void(const std::string&)> log;
    // Update progress: cur / total, status text (UTF-8)
    std::function<void(int cur, int total, const std::string& status)> progress;
    // Ask Yes/No confirmation on UI thread (returns true for Yes)
    std::function<bool(const std::string& title_cz, const std::string& message_cz)> confirm;
    // Stop flag checked in every loop
    volatile LONG* stop_flag = nullptr;
};

struct WorkflowSummary {
    bool completed = false;
    bool stopped = false;
    int total_files = 0;
    int moved = 0;
    int review = 0;
    int kept = 0;
    int errors = 0;
    double elapsed_sec = 0.0;
    std::wstring html_report_path;
};

std::string workflow_mode_name(WorkflowMode m);

WorkflowSummary run_workflow(
    WorkflowMode mode,
    const std::wstring& root_folder,
    const AppConfig& cfg,
    const WorkflowCallbacks& cb);

} // namespace ff
