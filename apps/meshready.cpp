#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void print_usage(std::ostream& out) {
    out << "meshready: triangle mesh repair\n"
           "\n"
           "Usage:\n"
           "  meshready <input> -o <output> [--report <report.json>] [--ascii]\n"
           "  meshready -h\n"
           "\n"
           "Reads an STL or PLY triangle mesh, prints topology stats, and writes\n"
           "the mesh. Repair operations are not implemented yet and do not change\n"
           "the mesh.\n"
           "\n"
           "  -o, --output <path>   Output mesh path (.stl or .ply)\n"
           "  --report <path>       Write a JSON file of the topology stats\n"
           "  --ascii               Write ASCII STL or ASCII PLY (binary is the default)\n"
           "  -h, --help            Show this help\n"
           "\n"
           "The output format follows the output extension. STL vertices that share\n"
           "an exact position are welded. PLY vertex indices are kept as stored.\n";
}

std::string require_value(const std::vector<std::string>& args, std::size_t& index,
                          const std::string& flag) {
    if (index + 1 >= args.size()) {
        throw std::runtime_error("missing value for " + flag);
    }
    ++index;
    return args[index];
}

int run(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    std::string input;
    std::string output;
    std::string report_path;
    bool ascii = false;
    bool saw_output = false;
    bool saw_report = false;

    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string& arg = args[index];
        if (arg == "-h" || arg == "--help") {
            print_usage(std::cout);
            return 0;
        }
        if (arg == "-o" || arg == "--output") {
            if (saw_output) {
                throw std::runtime_error("output path given more than once");
            }
            output = require_value(args, index, arg);
            saw_output = true;
            continue;
        }
        if (arg == "--report") {
            if (saw_report) {
                throw std::runtime_error("report path given more than once");
            }
            report_path = require_value(args, index, arg);
            saw_report = true;
            continue;
        }
        if (arg == "--ascii") {
            ascii = true;
            continue;
        }
        if (!arg.empty() && arg[0] == '-') {
            throw std::runtime_error("unknown option " + arg);
        }
        if (!input.empty()) {
            throw std::runtime_error("unexpected extra argument " + arg);
        }
        input = arg;
    }

    if (input.empty() || !saw_output) {
        print_usage(std::cerr);
        return 1;
    }

    const meshready::LoadedMesh loaded = meshready::load_mesh(input);
    meshready::HalfedgeMesh mesh = loaded.mesh;
    const meshready::MeshStats stats = mesh.stats();

    std::cout << "input_format: " << meshready::to_string(loaded.format) << "\n";
    std::cout << "vertices: " << stats.vertices << "\n";
    std::cout << "faces: " << stats.faces << "\n";
    std::cout << "edges: " << stats.edges << "\n";
    std::cout << "boundary_loops: " << stats.boundary_loops << "\n";
    std::cout << "components: " << stats.components << "\n";
    std::cout << "non_manifold_edges: " << stats.non_manifold_edges << "\n";
    std::cout << "degenerate_faces_skipped: " << mesh.skipped_degenerate_face_count() << "\n";

    // Stubs. Thresholds are not applied until the repair passes exist.
    (void)meshready::fill_small_holes(mesh, 0);
    (void)meshready::remove_small_components(mesh, 0, false);
    (void)meshready::fix_non_manifold(mesh);
    std::cout << "repairs: unchanged (not implemented)\n";

    const meshready::MeshFormat output_format = meshready::format_from_path(output, ascii);
    meshready::write_mesh(output, mesh.to_soup(), output_format);
    std::cout << "output_format: " << meshready::to_string(output_format) << "\n";
    std::cout << "wrote: " << output << "\n";

    if (saw_report) {
        meshready::StatsReport report;
        report.input_path = input;
        report.output_path = output;
        report.input_format = meshready::to_string(loaded.format);
        report.output_format = meshready::to_string(output_format);
        report.stats = stats;
        report.degenerate_faces_skipped = mesh.skipped_degenerate_face_count();
        meshready::write_stats_report(report_path, report);
        std::cout << "report: " << report_path << "\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "meshready: " << error.what() << "\n";
        return 1;
    }
}
