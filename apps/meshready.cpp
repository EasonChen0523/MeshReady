#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void print_usage(std::ostream& out) {
    out << "meshready: triangle mesh repair\n"
           "\n"
           "Usage:\n"
           "  meshready <input> -o <output> [--fill-holes <max_boundary_edges>]\n"
           "            [--mark-added] [--report <report.json>] [--ascii]\n"
           "  meshready -h\n"
           "\n"
           "Reads an STL or PLY triangle mesh, optionally fills small holes, prints\n"
           "topology stats for the mesh that is written, and writes that mesh.\n"
           "Removing small components and fixing non-manifold edges are not\n"
           "implemented yet and do not change the mesh.\n"
           "\n"
           "  -o, --output <path>              Output mesh path (.stl or .ply)\n"
           "  --fill-holes <max_boundary_edges>\n"
           "                                   Fill boundary loops of at most this\n"
           "                                   many edges. Off unless this flag is\n"
           "                                   set. 32 is a starting value for small\n"
           "                                   holes. At most 512; larger values are\n"
           "                                   rejected, and loops longer than 512\n"
           "                                   edges are skipped. When the mesh has\n"
           "                                   more than one boundary, the largest\n"
           "                                   loop is kept, so an open surface is\n"
           "                                   not forced shut. Loops that touch\n"
           "                                   non-manifold vertices or edges are\n"
           "                                   skipped. Keep the value below the\n"
           "                                   outer boundary length.\n"
           "  --mark-added                     On PLY output, write a per-face uchar\n"
           "                                   property named added. 0 is a face that\n"
           "                                   was already in the input. 1 is a face\n"
           "                                   appended by repair (hole filling).\n"
           "                                   Omitted unless this flag is set, so\n"
           "                                   default PLY output is unchanged.\n"
           "                                   Not valid with STL output, which has\n"
           "                                   no place for a per-face property.\n"
           "  --report <path>                  Write a JSON file of the topology stats\n"
           "  --ascii                          Write ASCII STL or ASCII PLY\n"
           "                                   (binary is the default)\n"
           "  -h, --help                       Show this help\n"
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

int require_non_negative_int(const std::vector<std::string>& args, std::size_t& index,
                             const std::string& flag) {
    const std::string text = require_value(args, index, flag);
    if (text.empty() || text[0] == '-') {
        throw std::runtime_error(flag + " expects a non-negative integer");
    }
    long long value = 0;
    for (char character : text) {
        if (character < '0' || character > '9') {
            throw std::runtime_error(flag + " expects a non-negative integer");
        }
        value = value * 10 + (character - '0');
        if (value > std::numeric_limits<int>::max()) {
            throw std::runtime_error(flag + " is out of range");
        }
    }
    return static_cast<int>(value);
}

int run(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    std::string input;
    std::string output;
    std::string report_path;
    bool ascii = false;
    bool fill_holes = false;
    bool mark_added = false;
    int max_boundary_edges = 0;
    bool saw_output = false;
    bool saw_report = false;
    bool saw_fill = false;
    bool saw_mark = false;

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
        if (arg == "--mark-added") {
            if (saw_mark) {
                throw std::runtime_error("mark-added given more than once");
            }
            mark_added = true;
            saw_mark = true;
            continue;
        }
        if (arg == "--fill-holes") {
            if (saw_fill) {
                throw std::runtime_error("fill-holes given more than once");
            }
            max_boundary_edges = require_non_negative_int(args, index, arg);
            if (max_boundary_edges > meshready::kMaxBoundaryEdges) {
                throw std::runtime_error("--fill-holes expects at most 512");
            }
            fill_holes = true;
            saw_fill = true;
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
    // Hole filling only appends faces, so indices below this count are the
    // input faces and anything after them was added by this run.
    const int faces_before_repair = mesh.face_count();
    meshready::RepairReport fill_report;
    if (fill_holes) {
        fill_report = meshready::fill_small_holes(mesh, max_boundary_edges);
    }
    (void)meshready::remove_small_components(mesh, 0, false);
    (void)meshready::fix_non_manifold(mesh);

    const meshready::MeshStats stats = mesh.stats();
    std::cout << "input_format: " << meshready::to_string(loaded.format) << "\n";
    std::cout << "vertices: " << stats.vertices << "\n";
    std::cout << "faces: " << stats.faces << "\n";
    std::cout << "edges: " << stats.edges << "\n";
    std::cout << "boundary_loops: " << stats.boundary_loops << "\n";
    std::cout << "components: " << stats.components << "\n";
    std::cout << "non_manifold_edges: " << stats.non_manifold_edges << "\n";
    std::cout << "degenerate_faces_skipped: " << mesh.skipped_degenerate_face_count() << "\n";
    if (!fill_holes) {
        std::cout << "fill_holes: off\n";
    } else {
        std::cout << "fill_holes: applied\n";
        std::cout << "fill_holes_max_boundary_edges: " << fill_report.max_boundary_edges << "\n";
        std::cout << "boundary_loops_found: " << fill_report.boundary_loops_found << "\n";
        std::cout << "holes_filled: " << fill_report.holes_filled << "\n";
        std::cout << "holes_skipped: " << fill_report.holes_skipped << "\n";
        std::cout << "faces_added: " << fill_report.faces_added << "\n";
        std::cout << "vertices_added: " << fill_report.vertices_added << "\n";
        std::cout << "largest_boundary_preserved: "
                  << (fill_report.largest_boundary_preserved ? "yes" : "no") << "\n";
        for (const meshready::SkippedBoundary& skipped : fill_report.skipped) {
            std::cout << "skipped_boundary: " << skipped.edge_count << " " << skipped.reason << "\n";
        }
    }

    const meshready::MeshFormat output_format = meshready::format_from_path(output, ascii);
    meshready::TriangleSoup soup = mesh.to_soup();
    if (mark_added) {
        if (meshready::is_stl(output_format)) {
            throw std::runtime_error("--mark-added applies only to PLY output");
        }
        const std::size_t original = static_cast<std::size_t>(faces_before_repair);
        if (soup.faces.size() < original) {
            throw std::runtime_error("repair removed faces; --mark-added cannot label them");
        }
        soup.face_added.assign(soup.faces.size(), 0);
        for (std::size_t index = original; index < soup.faces.size(); ++index) {
            soup.face_added[index] = 1;
        }
        int marked = 0;
        for (unsigned char flag : soup.face_added) {
            if (flag != 0) {
                ++marked;
            }
        }
        std::cout << "mark_added: " << marked << "\n";
    } else {
        std::cout << "mark_added: off\n";
    }
    meshready::write_mesh(output, soup, output_format);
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
        report.fill_holes_applied = fill_holes;
        report.fill_holes = fill_report;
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
