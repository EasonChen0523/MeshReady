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

void write_stats_report(const std::string& path, const StatsReport& report) {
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
    out << "    \"fill_small_holes\": \"stub\",\n";
    out << "    \"remove_small_components\": \"stub\",\n";
    out << "    \"fix_non_manifold\": \"stub\"\n";
    out << "  }\n";
    out << "}\n";

    std::ofstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("failed to open " + path + " for writing");
    }
    file << out.str();
    file.flush();
    byteio::check_stream(file, path);
}

}  // namespace meshready
