#pragma once

#include "meshready/types.hpp"

#include <string>

namespace meshready {

// JSON stats report. Repair fields are written as stubs until the repair
// passes modify the mesh.
struct StatsReport {
    std::string input_path;
    std::string output_path;
    std::string input_format;
    std::string output_format;
    MeshStats stats;
    int degenerate_faces_skipped = 0;
};

// Hand-written JSON. Throws std::runtime_error if the file cannot be written.
void write_stats_report(const std::string& path, const StatsReport& report);

}  // namespace meshready
