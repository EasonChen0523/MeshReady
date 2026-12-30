#include "meshready/report.hpp"

#include "byte_io.hpp"

#include <cmath>
#include <charconv>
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

// Shortest round-trip decimal for a double, so an epsilon of 1e-4 prints
// as 1e-04 instead of 0.00010000000000000000479.
std::string format_double(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec == std::errc()) {
        return std::string(buffer, result.ptr);
    }
    std::ostringstream out;
    out << value;
    return out.str();
}


// One side (before or after) of the checklist: topology counts, the
// duplicate-point diagnosis for that side, and the closed-shell flag.
// Closed shell means faces > 0, no boundary loops, no non-manifold
// edges; an open intraoral scan is expected to report false here.
void write_checklist_side(std::ostringstream& out, const char* name, const MeshStats& stats,
                          const DuplicatePointDiagnosis& diagnosis, bool last) {
    out << "    \"" << name << "\": {\n";
    out << "      \"vertices\": " << stats.vertices << ",\n";
    out << "      \"faces\": " << stats.faces << ",\n";
    out << "      \"edges\": " << stats.edges << ",\n";
    out << "      \"boundary_loops\": " << stats.boundary_loops << ",\n";
    out << "      \"boundary_edges\": " << stats.boundary_edges << ",\n";
    out << "      \"components\": " << stats.components << ",\n";
    out << "      \"non_manifold_edges\": " << stats.non_manifold_edges << ",\n";
    out << "      \"closed_shell\": " << (is_closed_shell(stats) ? "true" : "false") << ",\n";
    out << "      \"duplicate_points\": {\n";
    out << "        \"epsilon\": " << format_double(diagnosis.epsilon) << ",\n";
    out << "        \"exact_duplicate_groups\": " << diagnosis.exact_duplicate_groups << ",\n";
    out << "        \"exact_duplicate_vertices\": " << diagnosis.exact_duplicate_vertices
        << ",\n";
    out << "        \"near_duplicate_groups\": " << diagnosis.near_duplicate_groups << ",\n";
    out << "        \"near_duplicate_vertices\": " << diagnosis.near_duplicate_vertices << "\n";
    out << "      }\n";
    out << "    }" << (last ? "\n" : ",\n");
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
    out << "  \"boundary_edges\": " << report.stats.boundary_edges << ",\n";
    out << "  \"closed_shell\": " << (is_closed_shell(report.stats) ? "true" : "false")
        << ",\n";
    out << "  \"degenerate_faces_skipped\": " << report.degenerate_faces_skipped << ",\n";
    if (report.has_checklist) {
        out << "  \"checklist\": {\n";
        write_checklist_side(out, "before", report.input_stats, report.diagnosis, false);
        write_checklist_side(out, "after", report.stats, report.diagnosis_after, true);
        out << "  },\n";
    }
    out << "  \"diagnosis\": {\n";
    out << "    \"duplicate_points\": {\n";
    out << "      \"epsilon\": " << format_double(report.diagnosis.epsilon) << ",\n";
    out << "      \"exact_duplicate_groups\": " << report.diagnosis.exact_duplicate_groups
        << ",\n";
    out << "      \"exact_duplicate_vertices\": " << report.diagnosis.exact_duplicate_vertices
        << ",\n";
    out << "      \"near_duplicate_groups\": " << report.diagnosis.near_duplicate_groups
        << ",\n";
    out << "      \"near_duplicate_vertices\": " << report.diagnosis.near_duplicate_vertices
        << ",\n";
    out << "      \"median_edge_length\": " << format_double(report.diagnosis.median_edge_length)
        << ",\n";
    out << "      \"epsilon_check\": \"" << to_string(report.diagnosis.epsilon_check) << "\"\n";
    out << "    }\n";
    out << "  },\n";
    out << "  \"repairs\": {\n";
    if (!report.weld_duplicate_points_applied) {
        out << "    \"weld_duplicate_points\": \"off\",\n";
    } else {
        const RepairReport& welded = report.weld_duplicate_points;
        out << "    \"weld_duplicate_points\": {\n";
        out << "      \"status\": \"applied\",\n";
        out << "      \"epsilon\": " << format_double(welded.weld_epsilon) << ",\n";
        out << "      \"vertices_merged\": " << welded.vertices_merged << ",\n";
        out << "      \"faces_removed\": " << welded.faces_removed << ",\n";
        out << "      \"duplicate_faces_removed\": " << welded.duplicate_faces_removed << ",\n";
        out << "      \"opposite_face_pairs_kept\": " << welded.opposite_face_pairs_kept
            << "\n";
        out << "    },\n";
    }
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
        out << "      \"rim_spike_faces_removed\": " << fill.rim_spike_faces_removed << ",\n";
        out << "      \"rim_flaps_removed\": " << fill.rim_flaps_removed << ",\n";
        out << "      \"rim_flap_faces_removed\": " << fill.rim_flap_faces_removed << ",\n";
        out << "      \"rim_folds_removed\": " << fill.rim_folds_removed << ",\n";
        out << "      \"rim_fold_faces_removed\": " << fill.rim_fold_faces_removed << ",\n";
        out << "      \"edge_strips_removed\": " << fill.edge_strips_removed << ",\n";
        out << "      \"edge_strip_faces_removed\": " << fill.edge_strip_faces_removed << ",\n";
        out << "      \"edge_strips\": [";
        if (fill.edge_strips.empty()) {
            out << "],\n";
        } else {
            out << "\n";
            const auto triple = [&out](const std::array<double, 3>& value) {
                out << "[" << format_double(value[0]) << ", " << format_double(value[1]) << ", "
                    << format_double(value[2]) << "]";
            };
            for (std::size_t index = 0; index < fill.edge_strips.size(); ++index) {
                const EdgeStrip& strip = fill.edge_strips[index];
                out << "        {\"hole_edges\": " << strip.hole_edges << ", \"faces\": " << strip.faces
                    << ", \"min\": ";
                triple(strip.min);
                out << ", \"max\": ";
                triple(strip.max);
                out << "}";
                if (index + 1 != fill.edge_strips.size()) {
                    out << ",";
                }
                out << "\n";
            }
            out << "      ],\n";
        }
        out << "      \"hole_diagnosis\": [";
        if (fill.hole_diagnoses.empty()) {
            out << "],\n";
        } else {
            out << "\n";
            // Extreme coordinates can overflow; JSON has no infinity or NaN.
            const auto angle = [](double value) {
                return value >= 0 && std::isfinite(value) ? format_double(value) : std::string("-1");
            };
            const auto coordinate = [](double value) {
                return std::isfinite(value) ? format_double(value) : std::string("null");
            };
            for (std::size_t index = 0; index < fill.hole_diagnoses.size(); ++index) {
                const HoleDiagnosis& item = fill.hole_diagnoses[index];
                out << "        {\"edges\": " << item.edges << ", \"center\": [" << coordinate(item.center[0])
                    << ", " << coordinate(item.center[1]) << ", " << coordinate(item.center[2])
                    << "], \"result\": \"" << json_escape(item.result) << "\", \"faces_added\": "
                    << item.faces_added << ", \"vertices_added\": " << item.vertices_added
                    << ", \"lid_bend\": " << angle(item.lid_bend) << ", \"smooth_bend\": " << angle(item.smooth_bend)
                    << ", \"smooth_note\": \"" << json_escape(item.smooth_note) << "\", \"membrane_bend\": "
                    << angle(item.membrane_bend) << ", \"membrane_note\": \"" << json_escape(item.membrane_note)
                    << "\", \"rim_slivers\": " << item.rim_slivers << ", \"fold_edges\": " << item.fold_edges
                    << ", \"max_fold\": " << angle(item.max_fold) << ", \"pieces\": [";
                for (std::size_t piece = 0; piece < item.pieces.size(); ++piece) {
                    out << (piece == 0 ? "" : ", ") << item.pieces[piece];
                }
                out << "], \"flaps_found\": " << item.flaps_found << ", \"opened_bend\": " << angle(item.opened_bend)
                    << ", \"flap_note\": \"" << json_escape(item.flap_note) << "\", \"fold_faces\": " << item.fold_faces
                    << ", \"folded_bend\": " << angle(item.folded_bend) << ", \"fold_note\": \""
                    << json_escape(item.fold_note) << "\"}";
                if (index + 1 != fill.hole_diagnoses.size()) {
                    out << ",";
                }
                out << "\n";
            }
            out << "      ],\n";
        }
        out << "      \"outer_boundaries_kept\": " << fill.outer_boundaries_kept << ",\n";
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
        out << "      \"non_manifold_edges_fixed\": " << fixed.non_manifold_edges_fixed;
        if (report.non_manifold_edges_on_reload >= 0) {
            out << ",\n      \"non_manifold_edges_on_reload\": "
                << report.non_manifold_edges_on_reload;
        }
        out << "\n";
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
