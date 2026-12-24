#pragma once

#include "meshready/repair.hpp"
#include "meshready/types.hpp"

#include <string>

namespace meshready {

// JSON stats report. The diagnosis describes the input mesh as loaded,
// before any repair pass runs. Each repair pass is recorded when its
// *_applied flag is set; otherwise the report says "off" for that pass.
//
// When has_checklist is set, the JSON also carries a "checklist" section
// with the same counts before and after repair (input_stats/diagnosis
// versus stats/diagnosis_after, each with its closed_shell flag), which
// the viewer renders as its before/after health-check table. The CLI and
// the WebAssembly entry point always set it; the top-level counts keep
// describing the output mesh either way.
struct StatsReport {
    std::string input_path;
    std::string output_path;
    std::string input_format;
    std::string output_format;
    MeshStats stats;
    int degenerate_faces_skipped = 0;
    DuplicatePointDiagnosis diagnosis;
    bool has_checklist = false;
    MeshStats input_stats;
    DuplicatePointDiagnosis diagnosis_after;
    bool weld_duplicate_points_applied = false;
    RepairReport weld_duplicate_points;
    bool fill_holes_applied = false;
    RepairReport fill_holes;
    bool remove_small_components_applied = false;
    RepairReport remove_small_components;
    bool fix_non_manifold_applied = false;
    RepairReport fix_non_manifold;
    // Non-manifold edges found when the written file is loaded again. Set
    // only when vertices were split and the output is STL, where loading
    // joins them again; -1 otherwise, and then left out of the report.
    int non_manifold_edges_on_reload = -1;
};

// Hand-written JSON text. write_stats_report stores these exact bytes.
std::string stats_report_json(const StatsReport& report);

// Writes stats_report_json. Throws std::runtime_error if the file cannot be written.
void write_stats_report(const std::string& path, const StatsReport& report);

}  // namespace meshready
