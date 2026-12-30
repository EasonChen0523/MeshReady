#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef MESHREADY_VERSION
#define MESHREADY_VERSION "0.1.0"
#endif

namespace {

void print_usage(std::ostream& out) {
    out << "meshready: triangle mesh repair\n"
           "\n"
           "Usage:\n"
           "  meshready <input> -o <output> [--weld-duplicates [epsilon]]\n"
           "            [--remove-small-components <min_faces>]\n"
           "            [--keep-largest] [--fix-non-manifold]\n"
           "            [--fill-holes <max_boundary_edges>] [--fill-all-boundaries]\n"
           "            [--mark-added] [--report <report.json>] [--ascii]\n"
           "            [--double]\n"
           "  meshready -h\n"
           "  meshready --version\n"
           "\n"
           "Reads an STL or PLY triangle mesh, repairs it, prints topology stats\n"
           "for the mesh that is written, and writes that mesh. A duplicate-\n"
           "point diagnosis of the input mesh is always printed and recorded\n"
           "in the report. Repairs run in this order: weld duplicate points,\n"
           "remove small components, fix non-manifold edges, then fill small\n"
           "holes.\n"
           "\n"
           "  -o, --output <path>              Output mesh path (.stl or .ply)\n"
           "  --weld-duplicates [epsilon]      Merge vertices that share a\n"
           "                                   position, or lie within epsilon\n"
           "                                   (mesh units) of each other,\n"
           "                                   before the other repairs. The\n"
           "                                   optional epsilon defaults to\n"
           "                                   0.0001; 0 merges exact duplicates\n"
           "                                   only. An epsilon above half the\n"
           "                                   median edge length is refused,\n"
           "                                   and above a tenth of it the tool\n"
           "                                   warns: the mesh is then probably\n"
           "                                   in another unit than expected.\n"
           "                                   Faces collapsed by the\n"
           "                                   weld are dropped, and so are\n"
           "                                   repeated faces (same vertices,\n"
           "                                   same facing). Opposite-facing\n"
           "                                   pairs are kept. Off unless\n"
           "                                   this flag is set, because PLY\n"
           "                                   seams duplicate vertices on\n"
           "                                   purpose (UV or normal splits)\n"
           "                                   and welding destroys the split.\n"
           "                                   The duplicate-point diagnosis\n"
           "                                   is printed either way and never\n"
           "                                   modifies the mesh.\n"
           "  --remove-small-components <min_faces>\n"
           "                                   Remove every connected component\n"
           "                                   with fewer than this many faces.\n"
           "                                   Off unless this flag is set. 1 or\n"
           "                                   less removes nothing. A component\n"
           "                                   is faces joined by shared edges;\n"
           "                                   faces that meet only at a vertex\n"
           "                                   are separate components.\n"
           "  --keep-largest                    With --remove-small-components,\n"
           "                                   keep only the largest component\n"
           "                                   (ties go to the lowest face\n"
           "                                   index) and remove the rest. The\n"
           "                                   <min_faces> value is ignored.\n"
           "  --fix-non-manifold               Split vertices along non-manifold\n"
           "                                   edges (and pinched vertices) so\n"
           "                                   every edge has at most two\n"
           "                                   oppositely oriented faces. No\n"
           "                                   faces are deleted; vertices are\n"
           "                                   duplicated per umbrella. Off\n"
           "                                   unless this flag is set. Use PLY\n"
           "                                   output: loading an STL joins the\n"
           "                                   split vertices again, and the tool\n"
           "                                   warns when that undoes the fix.\n"
           "  --fill-holes <max_boundary_edges>\n"
           "                                   Fill boundary loops of at most this\n"
           "                                   many edges. Off unless this flag is\n"
           "                                   set. 128 is a starting value for the\n"
           "                                   small holes of an intraoral scan. At\n"
           "                                   most 512; larger values are\n"
           "                                   rejected, and loops longer than 512\n"
           "                                   edges are skipped. The outer boundary\n"
           "                                   of every separate piece is kept, so\n"
           "                                   an open surface is not forced shut.\n"
           "                                   Loops that touch non-manifold\n"
           "                                   vertices or edges are skipped.\n"
           "                                   Rim faces\n"
           "                                   folded back over their neighbor are\n"
           "                                   removed from holes that get filled.\n"
           "  --fill-all-boundaries            With --fill-holes, fill outer\n"
           "                                   boundaries too, up to the same\n"
           "                                   length. This caps open pieces. Off\n"
           "                                   unless this flag is set.\n"
           "  --mark-added                     On PLY output, write a per-face uchar\n"
           "                                   property named added. 0 is a face that\n"
           "                                   was already in the input. 1 is a face\n"
           "                                   appended by repair (hole filling).\n"
           "                                   Omitted unless this flag is set, so\n"
           "                                   default PLY output is unchanged.\n"
           "                                   Not valid with STL output, which has\n"
           "                                   no place for a per-face property.\n"
           "  --report <path>                  Write a JSON file of the topology stats.\n"
           "                                   The output and report paths must\n"
           "                                   differ from the input path and from\n"
           "                                   each other. Both files are written\n"
           "                                   atomically: a temporary file in the\n"
           "                                   same directory is renamed over the\n"
           "                                   destination, so a failure leaves the\n"
           "                                   old file untouched.\n"
           "  --ascii                          Write ASCII STL or ASCII PLY.\n"
           "                                   Binary is the default, and binary\n"
           "                                   output stores coordinates as\n"
           "                                   float32, so writing a double-\n"
           "                                   precision input to binary output\n"
           "                                   downcasts coordinates from double\n"
           "                                   to float32 (the tool warns on\n"
           "                                   stderr when that happens). ASCII\n"
           "                                   keeps full double precision.\n"
           "  --double                         Write binary PLY with double\n"
           "                                   (float64) vertex coordinates\n"
           "                                   instead of the default float32.\n"
           "                                   Binary PLY output only: combining\n"
           "                                   --double with --ascii or with an\n"
           "                                   .stl output is an error. Use it to\n"
           "                                   keep full precision from a double-\n"
           "                                   precision PLY input without going\n"
           "                                   to ASCII.\n"
           "  --version                        Print the version and exit\n"
           "  -h, --help                       Show this help\n"
           "\n"
           "The output format follows the output extension. STL vertices that share\n"
           "an exact position are welded on load, so the diagnosis normally\n"
           "reports zero exact duplicates for STL input; near-duplicates within\n"
           "epsilon are still reported. PLY vertex indices are kept as stored,\n"
           "including intentional seams, unless --weld-duplicates merges them.\n"
           "Binary output stores coordinates as float32 unless --double is used\n"
           "for binary PLY. Re-running the tool on its own binary output therefore\n"
           "loses precision from a double-precision input unless --ascii or\n"
           "--double (PLY only) is used; the tool warns on stderr when a double-\n"
           "precision input is written to float32 binary output. A value that\n"
           "starts with '-' is treated as a missing value, so a path that starts\n"
           "with a dash must be written with a leading ./ (for example ./-in.stl).\n";
}

std::string require_value(const std::vector<std::string>& args, std::size_t& index,
                          const std::string& flag) {
    if (index + 1 >= args.size() || (!args[index + 1].empty() && args[index + 1][0] == '-')) {
        // A following token that starts with '-' is another option, not a
        // value, so "-o --ascii" reports the missing output path instead of
        // treating "--ascii" as a path. Paths that really start with a dash
        // must be written with a leading ./ (for example ./-in.stl).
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

// True when the token is entirely a non-negative decimal number, so it can
// be the optional epsilon after --weld-duplicates. A file name such as
// "in.ply" or "123.ply" is not consumed; a negative value starts with '-'
// and is left for the unknown-option error, like other flag values.
bool looks_like_epsilon(const std::string& text) {
    if (text.empty() || (text[0] != '.' && (text[0] < '0' || text[0] > '9'))) {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    return end != text.c_str() && *end == '\0' && std::isfinite(value) && value >= 0;
}

double parse_epsilon(const std::string& text) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !std::isfinite(value) || value < 0) {
        throw std::runtime_error("--weld-duplicates expects a non-negative epsilon");
    }
    return value;
}

// Shortest round-trip decimal, matching the JSON report's epsilon format.
std::string format_epsilon(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec == std::errc()) {
        return std::string(buffer, result.ptr);
    }
    return std::to_string(value);
}

// True when two paths name the same file: equivalent() when both exist
// (covers symlinks and hard links), otherwise a lexical comparison of the
// weakly-canonical forms (covers "./in.stl" vs "in.stl").
bool same_path(const std::string& first, const std::string& second) {
    std::error_code ec;
    if (std::filesystem::exists(first, ec) && std::filesystem::exists(second, ec) &&
        std::filesystem::equivalent(first, second, ec) && !ec) {
        return true;
    }
    std::error_code ec_first;
    const std::filesystem::path canonical_first = std::filesystem::weakly_canonical(first, ec_first);
    if (ec_first) {
        return false;
    }
    std::error_code ec_second;
    const std::filesystem::path canonical_second =
        std::filesystem::weakly_canonical(second, ec_second);
    if (ec_second) {
        return false;
    }
    return canonical_first == canonical_second;
}

// A destination must not be an existing directory, and its parent
// directory must exist. Checked before any file is written, so a bad
// output or report path fails before the mesh is written.
void check_writable_destination(const std::string& path, const std::string& what) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        throw std::runtime_error(what + " path is a directory: " + path);
    }
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::error_code ec_parent;
        if (!std::filesystem::is_directory(parent, ec_parent)) {
            throw std::runtime_error(what + " directory does not exist: " + parent.string());
        }
    }
}

int run(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    std::string input;
    std::string output;
    std::string report_path;
    bool ascii = false;
    bool double_precision = false;
    bool fill_holes = false;
    bool fill_all = false;
    bool mark_added = false;
    bool weld_duplicates = false;
    double weld_epsilon = meshready::kDefaultDuplicateEpsilon;
    bool remove_small = false;
    bool keep_largest = false;
    bool fix_non_manifold = false;
    int max_boundary_edges = 0;
    int min_faces = 0;
    bool saw_output = false;
    bool saw_report = false;
    bool saw_fill = false;
    bool saw_mark = false;
    bool saw_weld = false;
    bool saw_remove = false;
    bool saw_keep_largest = false;
    bool saw_fix = false;
    bool saw_ascii = false;
    bool saw_double = false;

    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string& arg = args[index];
        if (arg == "-h" || arg == "--help") {
            print_usage(std::cout);
            return 0;
        }
        if (arg == "--version") {
            std::cout << "meshready " << MESHREADY_VERSION << "\n";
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
            if (saw_ascii) {
                throw std::runtime_error("ascii given more than once");
            }
            ascii = true;
            saw_ascii = true;
            continue;
        }
        if (arg == "--double") {
            if (saw_double) {
                throw std::runtime_error("double given more than once");
            }
            double_precision = true;
            saw_double = true;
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
        if (arg == "--weld-duplicates") {
            if (saw_weld) {
                throw std::runtime_error("weld-duplicates given more than once");
            }
            weld_duplicates = true;
            saw_weld = true;
            if (index + 1 < args.size() && looks_like_epsilon(args[index + 1])) {
                ++index;
                weld_epsilon = parse_epsilon(args[index]);
            }
            continue;
        }
        if (arg == "--remove-small-components") {
            if (saw_remove) {
                throw std::runtime_error("remove-small-components given more than once");
            }
            min_faces = require_non_negative_int(args, index, arg);
            remove_small = true;
            saw_remove = true;
            continue;
        }
        if (arg == "--keep-largest") {
            if (saw_keep_largest) {
                throw std::runtime_error("keep-largest given more than once");
            }
            keep_largest = true;
            saw_keep_largest = true;
            continue;
        }
        if (arg == "--fix-non-manifold") {
            if (saw_fix) {
                throw std::runtime_error("fix-non-manifold given more than once");
            }
            fix_non_manifold = true;
            saw_fix = true;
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
        if (arg == "--fill-all-boundaries") {
            if (fill_all) {
                throw std::runtime_error("fill-all-boundaries given more than once");
            }
            fill_all = true;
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
    if (saw_keep_largest && !saw_remove) {
        throw std::runtime_error("--keep-largest needs --remove-small-components");
    }
    if (fill_all && !saw_fill) {
        throw std::runtime_error("--fill-all-boundaries needs --fill-holes");
    }
    // Validate every output before reading or repairing anything: a bad
    // output or report path must fail before any file is touched, and the
    // input must never be overwritten by its own output or report.
    const meshready::MeshFormat output_format =
        meshready::format_from_path(output, ascii, double_precision);
    if (same_path(input, output)) {
        throw std::runtime_error("output path must differ from the input path: " + output);
    }
    check_writable_destination(output, "output");
    if (saw_report) {
        if (same_path(input, report_path)) {
            throw std::runtime_error("report path must differ from the input path: " + report_path);
        }
        if (same_path(output, report_path)) {
            throw std::runtime_error("report path must differ from the output path: " + report_path);
        }
        check_writable_destination(report_path, "report");
    }
    const meshready::LoadedMesh loaded = meshready::load_mesh(input);
    if (loaded.double_precision_input &&
        (output_format == meshready::MeshFormat::StlBinary ||
         output_format == meshready::MeshFormat::PlyBinaryLittleEndian)) {
        std::cerr << "meshready: warning: input coordinates are double precision but "
                     "binary output stores float32, so coordinates will be downcast "
                     "double->float32; use --double (binary PLY only) or --ascii to "
                     "keep full precision\n";
    }
    meshready::HalfedgeMesh mesh = loaded.mesh;
    // Duplicate-point diagnosis is read-only and always runs on the mesh as
    // loaded, at the weld epsilon when welding so the counts predict the
    // weld, otherwise at the default epsilon. STL exact duplicates were
    // already welded on load; PLY seams show up here.
    const meshready::DuplicatePointDiagnosis diagnosis =
        meshready::diagnose_duplicate_points(mesh, weld_epsilon);
    // Welding refuses an epsilon that is TooLarge, so with welding on only
    // Large gets past weld_duplicate_points.
    if (diagnosis.epsilon_check == meshready::EpsilonCheck::Large ||
        (diagnosis.epsilon_check == meshready::EpsilonCheck::TooLarge && !weld_duplicates)) {
        std::cerr << "meshready: warning: the duplicate-point epsilon ("
                  << format_epsilon(diagnosis.epsilon)
                  << ") is large next to the median edge length ("
                  << format_epsilon(diagnosis.median_edge_length)
                  << "), so near duplicates can be ordinary neighboring vertices"
                  << (weld_duplicates ? " and welding can remove real detail" : "")
                  << "; check the unit of the mesh\n";
    }
    // Before side of the report checklist, captured before any pass runs.
    const meshready::MeshStats input_stats = mesh.stats();
    // Repairs run in order: weld duplicate points, remove small components,
    // fix non-manifold edges, fill small holes. Welding first means a seam
    // that looked like two components becomes one before removal counts
    // components.
    meshready::RepairReport weld_report;
    if (weld_duplicates) {
        weld_report = meshready::weld_duplicate_points(mesh, weld_epsilon);
    }
    meshready::RepairReport remove_report;
    if (remove_small) {
        remove_report = meshready::remove_small_components(mesh, min_faces, keep_largest);
    }
    meshready::RepairReport fix_report;
    int vertices_split = 0;
    if (fix_non_manifold) {
        const int vertices_before = mesh.vertex_count();
        fix_report = meshready::fix_non_manifold(mesh);
        vertices_split = mesh.vertex_count() - vertices_before;
    }
    meshready::RepairReport fill_report;
    if (fill_holes) {
        fill_report = meshready::fill_small_holes(mesh, max_boundary_edges, fill_all);
    }

    const meshready::MeshStats stats = mesh.stats();
    // After side of the checklist diagnosis, at the same epsilon so the
    // before/after duplicate counts are comparable.
    const meshready::DuplicatePointDiagnosis diagnosis_after =
        meshready::diagnose_duplicate_points(mesh, weld_epsilon);
    std::cout << "input_format: " << meshready::to_string(loaded.format) << "\n";
    std::cout << "vertices: " << stats.vertices << "\n";
    std::cout << "faces: " << stats.faces << "\n";
    std::cout << "edges: " << stats.edges << "\n";
    std::cout << "boundary_loops: " << stats.boundary_loops << "\n";
    std::cout << "components: " << stats.components << "\n";
    std::cout << "non_manifold_edges: " << stats.non_manifold_edges << "\n";
    std::cout << "boundary_edges: " << stats.boundary_edges << "\n";
    // Closed shell = faces, no boundary loops, no non-manifold edges. An
    // open intraoral scan normally prints "no" here; that is expected,
    // not a defect, because outer boundaries are preserved.
    std::cout << "closed_shell: " << (meshready::is_closed_shell(stats) ? "yes" : "no") << "\n";
    std::cout << "degenerate_faces_skipped: " << mesh.skipped_degenerate_face_count() << "\n";
    std::cout << "duplicate_points_epsilon: " << format_epsilon(diagnosis.epsilon) << "\n";
    std::cout << "duplicate_points_epsilon_check: "
              << meshready::to_string(diagnosis.epsilon_check) << "\n";
    std::cout << "median_edge_length: " << format_epsilon(diagnosis.median_edge_length) << "\n";
    std::cout << "duplicate_points_exact_groups: " << diagnosis.exact_duplicate_groups << "\n";
    std::cout << "duplicate_points_exact_vertices: " << diagnosis.exact_duplicate_vertices
              << "\n";
    std::cout << "duplicate_points_near_groups: " << diagnosis.near_duplicate_groups << "\n";
    std::cout << "duplicate_points_near_vertices: " << diagnosis.near_duplicate_vertices << "\n";
    if (!weld_duplicates) {
        std::cout << "weld_duplicate_points: off\n";
    } else {
        std::cout << "weld_duplicate_points: applied\n";
        std::cout << "weld_vertices_merged: " << weld_report.vertices_merged << "\n";
        std::cout << "weld_faces_removed: " << weld_report.faces_removed << "\n";
        std::cout << "weld_duplicate_faces_removed: " << weld_report.duplicate_faces_removed
                  << "\n";
        std::cout << "weld_opposite_face_pairs_kept: " << weld_report.opposite_face_pairs_kept
                  << "\n";
    }
    if (!remove_small) {
        std::cout << "remove_small_components: off\n";
    } else {
        std::cout << "remove_small_components: applied\n";
        std::cout << "components_removed: " << remove_report.components_removed << "\n";
        std::cout << "faces_removed: " << remove_report.faces_removed << "\n";
    }
    if (!fix_non_manifold) {
        std::cout << "fix_non_manifold: off\n";
    } else {
        std::cout << "fix_non_manifold: applied\n";
        std::cout << "non_manifold_edges_fixed: " << fix_report.non_manifold_edges_fixed << "\n";
    }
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
        std::cout << "rim_spike_faces_removed: " << fill_report.rim_spike_faces_removed << "\n";
        std::cout << "rim_flaps_removed: " << fill_report.rim_flaps_removed << "\n";
        std::cout << "rim_flap_faces_removed: " << fill_report.rim_flap_faces_removed << "\n";
        std::cout << "rim_folds_removed: " << fill_report.rim_folds_removed << "\n";
        std::cout << "rim_fold_faces_removed: " << fill_report.rim_fold_faces_removed << "\n";
        std::cout << "edge_strips_removed: " << fill_report.edge_strips_removed << "\n";
        std::cout << "edge_strip_faces_removed: " << fill_report.edge_strip_faces_removed << "\n";
        std::cout << "outer_boundaries_kept: " << fill_report.outer_boundaries_kept << "\n";
        std::cout << "largest_boundary_preserved: "
                  << (fill_report.largest_boundary_preserved ? "yes" : "no") << "\n";
        for (const meshready::SkippedBoundary& skipped : fill_report.skipped) {
            std::cout << "skipped_boundary: " << skipped.edge_count << " " << skipped.reason << "\n";
        }
    }

    meshready::TriangleSoup soup = mesh.to_soup();
    if (mark_added) {
        if (meshready::is_stl(output_format)) {
            throw std::runtime_error("--mark-added applies only to PLY output");
        }
        soup.face_added = meshready::added_face_flags(mesh, fill_report);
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
    // STL repeats coordinates per triangle, and loading joins equal positions,
    // so the split copies become one vertex again. Load the file to report
    // what the next reader gets instead of guessing.
    int non_manifold_edges_on_reload = -1;
    if (vertices_split > 0 && meshready::is_stl(output_format)) {
        non_manifold_edges_on_reload = meshready::load_mesh(output).mesh.non_manifold_edge_count();
        std::cout << "non_manifold_edges_on_reload: " << non_manifold_edges_on_reload << "\n";
        std::cerr << "meshready: warning: --fix-non-manifold split vertices (" << vertices_split
                  << " added), but STL cannot store that: loading the file joins them again ("
                  << non_manifold_edges_on_reload
                  << " non-manifold edges on reload); write PLY to keep the fix\n";
    }

    if (saw_report) {
        meshready::StatsReport report;
        report.input_path = input;
        report.output_path = output;
        report.input_format = meshready::to_string(loaded.format);
        report.output_format = meshready::to_string(output_format);
        report.stats = stats;
        report.degenerate_faces_skipped = mesh.skipped_degenerate_face_count();
        report.diagnosis = diagnosis;
        report.has_checklist = true;
        report.input_stats = input_stats;
        report.diagnosis_after = diagnosis_after;
        report.weld_duplicate_points_applied = weld_duplicates;
        report.weld_duplicate_points = weld_report;
        report.fill_holes_applied = fill_holes;
        report.fill_holes = fill_report;
        report.remove_small_components_applied = remove_small;
        report.remove_small_components = remove_report;
        report.fix_non_manifold_applied = fix_non_manifold;
        report.fix_non_manifold = fix_report;
        report.non_manifold_edges_on_reload = non_manifold_edges_on_reload;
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
