#pragma once

#include "meshready/repair.hpp"
#include "meshready/types.hpp"

#include <string>

namespace meshready {

// JSON stats report. Hole filling is recorded when fill_holes_applied is set.
// The other repair passes are still stubs.
struct StatsReport {
    std::string input_path;
    std::string output_path;
    std::string input_format;
    std::string output_format;
    MeshStats stats;
    int degenerate_faces_skipped = 0;
    bool fill_holes_applied = false;
    RepairReport fill_holes;
};

// Hand-written JSON. Throws std::runtime_error if the file cannot be written.
void write_stats_report(const std::string& path, const StatsReport& report);

}  // namespace meshready
