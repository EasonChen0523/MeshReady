#include "meshready/report.hpp"

#include "byte_io.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace meshready {
namespace {

std::string json_escape(const std::string& text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (unsigned char character : text) {
        switch (character) {
        case '"':
            escaped += "\\\"";
            break;
        case '\\':
            escaped += "\\\\";
            break;
        case '\b':
            escaped += "\\b";
            break;
        case '\f':
            escaped += "\\f";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            if (character < 0x20) {
                const char hex[] = "0123456789abcdef";
                escaped += "\\u00";
                escaped += hex[character >> 4];
                escaped += hex[character & 0x0f];
            } else {
                escaped += static_cast<char>(character);
            }
            break;
        }
    }
    return escaped;
}

}  // namespace

std::string stats_report_json(const StatsReport& report) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"input\": \"" << json_escape(report.input_path) << "\",\n";
    out << "  \"output\": \"" << json_escape(report.output_path) << "\",\n";
    out << "  \"input_format\": \"" << json_escape(report.input_format) << "\",\n";
    out << "  \"output_format\": \"" << json_escape(report.output_format) << "\",\n";
    out << "  \"vertices\": " << report.stats.vertices << ",\n";
    out << "  \"faces\": " << report.stats.faces << ",\n";
    out << "  \"edges\": " << report.stats.edges << ",\n";
    out << "  \"boundary_loops\": " << report.stats.boundary_loops << ",\n";
    out << "  \"components\": " << report.stats.components << ",\n";
    out << "  \"non_manifold_edges\": " << report.stats.non_manifold_edges << ",\n";
    out << "  \"degenerate_faces_skipped\": " << report.degenerate_faces_skipped << ",\n";
    out << "  \"repairs\": {\n";
    if (!report.fill_holes_applied) {
        out << "    \"fill_small_holes\": \"off\",\n";
    } else {
        const RepairReport& fill = report.fill_holes;
        out << "    \"fill_small_holes\": {\n";
        out << "      \"status\": \"applied\",\n";
        out << "      \"max_boundary_edges\": " << fill.max_boundary_edges << ",\n";
        out << "      \"boundary_loops_found\": " << fill.boundary_loops_found << ",\n";
        out << "      \"holes_filled\": " << fill.holes_filled << ",\n";
        out << "      \"holes_skipped\": " << fill.holes_skipped << ",\n";
        out << "      \"faces_added\": " << fill.faces_added << ",\n";
        out << "      \"vertices_added\": " << fill.vertices_added << ",\n";
        out << "      \"largest_boundary_preserved\": "
            << (fill.largest_boundary_preserved ? "true" : "false") << ",\n";
        out << "      \"skipped\": [";
        if (fill.skipped.empty()) {
            out << "]\n";
        } else {
            out << "\n";
            for (std::size_t index = 0; index < fill.skipped.size(); ++index) {
                const SkippedBoundary& skipped = fill.skipped[index];
                out << "        {\"edge_count\": " << skipped.edge_count << ", \"reason\": \""
                    << json_escape(skipped.reason) << "\"}";
                if (index + 1 != fill.skipped.size()) {
                    out << ",";
                }
                out << "\n";
            }
            out << "      ]\n";
        }
        out << "    },\n";
    }
    if (!report.remove_small_components_applied) {
        out << "    \"remove_small_components\": \"off\",\n";
    } else {
        const RepairReport& removed = report.remove_small_components;
        out << "    \"remove_small_components\": {\n";
        out << "      \"status\": \"applied\",\n";
        out << "      \"components_removed\": " << removed.components_removed << ",\n";
        out << "      \"faces_removed\": " << removed.faces_removed << "\n";
        out << "    },\n";
    }
    if (!report.fix_non_manifold_applied) {
        out << "    \"fix_non_manifold\": \"off\"\n";
    } else {
        const RepairReport& fixed = report.fix_non_manifold;
        out << "    \"fix_non_manifold\": {\n";
        out << "      \"status\": \"applied\",\n";
        out << "      \"non_manifold_edges_fixed\": " << fixed.non_manifold_edges_fixed << "\n";
        out << "    }\n";
    }
    out << "  }\n";
    out << "}\n";
    return out.str();
}

void write_stats_report(const std::string& path, const StatsReport& report) {
    const std::string text = stats_report_json(report);
    // Write to a temp file in the same directory and rename it over the
    // destination, so a failure mid-write leaves the old file untouched
    // instead of a truncated one.
    const std::string temp = byteio::temp_path_for(path);
    try {
        std::ofstream file(temp, std::ios::binary);
        if (!file) {
            throw std::runtime_error("failed to open " + path + " for writing");
        }
        file << text;
        file.flush();
        byteio::check_stream(file, path);
        file.close();
        byteio::check_stream(file, path);
    } catch (...) {
        byteio::remove_temp_file(temp);
        throw;
    }
    byteio::commit_temp_file(temp, path);
}

}  // namespace meshready
