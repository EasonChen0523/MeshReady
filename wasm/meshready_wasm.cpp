// Browser entry point for meshready_core.
//
// This is the only file that includes Emscripten. The core library stays on
// the C++17 standard library; Emscripten is the compiler that produces the
// WebAssembly module, not a mesh library. The function below runs hole
// filling, like the CLI with --fill-holes and --mark-added, and it always
// writes binary little-endian PLY. A duplicate-point diagnosis of the input
// always runs and is recorded in the report. When the caller asks to weld
// duplicate points, vertices within the default epsilon merge first (the
// CLI's --weld-duplicates); remove-floating then keeps only the largest
// component (the CLI's --keep-largest); fix-non-manifold then splits those
// edges (the CLI's --fix-non-manifold); hole filling runs last. That
// weld -> remove -> fix -> fill order matches the CLI pipeline, and the
// JSON report says "off" for each optional pass the caller did not ask for.
// The report carries a before/after checklist, and the result also returns
// the non-manifold edge segments (before and after) as flat Float32Arrays
// of xyz endpoint pairs so the viewer can draw them pink/magenta next to
// the red boundary edges. Segment lists stop at kMaxProblemEdgeSegments;
// the exact totals and a truncated flag ride along.

#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// Largest input the WebAssembly entry point accepts, matching the viewer
// limit in viewer/js/parse.js (MAX_MESH_BYTES). Checked before the bytes
// are copied into WebAssembly memory, so an oversized file is rejected
// instead of growing the module towards its 2 GB memory cap.
constexpr std::size_t kMaxInputBytes = 100 * 1024 * 1024;

std::string repaired_filename(const std::string& filename) {
    const std::size_t slash = filename.find_last_of("/\\");
    const std::string base = slash == std::string::npos ? filename : filename.substr(slash + 1);
    const std::size_t dot = base.find_last_of('.');
    const std::string stem = (dot == std::string::npos || dot == 0) ? base : base.substr(0, dot);
    if (stem.empty()) {
        return "repaired.ply";
    }
    return stem + "-repaired.ply";
}

std::size_t input_byte_length(const emscripten::val& input) {
    if (input.isNull() || input.isUndefined()) {
        throw std::runtime_error("mesh bytes are missing");
    }
    emscripten::val view = input;
    if (input["length"].isUndefined()) {
        view = emscripten::val::global("Uint8Array").new_(input);
    }
    return view["length"].as<std::size_t>();
}

std::vector<unsigned char> bytes_from_js(const emscripten::val& input) {
    const std::size_t length = input_byte_length(input);
    emscripten::val view = input;
    if (input["length"].isUndefined()) {
        view = emscripten::val::global("Uint8Array").new_(input);
    }
    std::vector<unsigned char> bytes(length);
    if (length == 0) {
        return bytes;
    }
    emscripten::val memory(emscripten::typed_memory_view(bytes.size(), bytes.data()));
    memory.call<void>("set", view);
    return bytes;
}

emscripten::val segments_to_js(const std::vector<meshready::EdgeSegment>& segments) {
    std::vector<float> flat;
    flat.reserve(segments.size() * 6);
    for (const meshready::EdgeSegment& segment : segments) {
        flat.push_back(static_cast<float>(segment.a.x));
        flat.push_back(static_cast<float>(segment.a.y));
        flat.push_back(static_cast<float>(segment.a.z));
        flat.push_back(static_cast<float>(segment.b.x));
        flat.push_back(static_cast<float>(segment.b.y));
        flat.push_back(static_cast<float>(segment.b.z));
    }
    emscripten::val ctor = emscripten::val::global("Float32Array");
    if (flat.empty()) {
        return ctor.new_(0);
    }
    emscripten::val memory(emscripten::typed_memory_view(flat.size(), flat.data()));
    return ctor.new_(memory);
}

emscripten::val bytes_to_js(const std::vector<unsigned char>& bytes) {
    emscripten::val ctor = emscripten::val::global("Uint8Array");
    if (bytes.empty()) {
        return ctor.new_(0);
    }
    emscripten::val memory(emscripten::typed_memory_view(bytes.size(), bytes.data()));
    return ctor.new_(memory);
}

emscripten::val failure(const std::string& message) {
    emscripten::val result = emscripten::val::object();
    result.set("ok", false);
    result.set("error", message);
    result.set("reportJson", std::string());
    result.set("ply", emscripten::val::null());
    result.set("outputName", std::string());
    result.set("nonManifoldSegments", emscripten::val::null());
    result.set("beforeNonManifoldSegments", emscripten::val::null());
    return result;
}

emscripten::val repair_mesh(const emscripten::val& input, const std::string& filename,
                            int max_boundary_edges, bool remove_floating,
                            bool fix_non_manifold, bool weld_duplicates) {
    try {
        if (max_boundary_edges < 0) {
            throw std::runtime_error("max boundary edges must be a non-negative integer");
        }
        if (max_boundary_edges > meshready::kMaxBoundaryEdges) {
            throw std::runtime_error("max boundary edges must be at most 512");
        }
        if (filename.empty()) {
            throw std::runtime_error("a file name with a .stl or .ply extension is required");
        }
        if (input_byte_length(input) > kMaxInputBytes) {
            throw std::runtime_error("mesh file is too large for in-browser repair (limit 100 MB)");
        }
        const std::vector<unsigned char> bytes = bytes_from_js(input);
        meshready::LoadedMesh loaded = meshready::load_mesh_bytes(bytes, filename);
        meshready::HalfedgeMesh mesh = std::move(loaded.mesh);
        const meshready::DuplicatePointDiagnosis diagnosis =
            meshready::diagnose_duplicate_points(mesh);
        // Before side of the checklist, plus the input's non-manifold
        // segments so the viewer can paint the Before mesh pink too.
        const meshready::MeshStats input_stats = mesh.stats();
        const std::vector<meshready::EdgeSegment> before_segments =
            mesh.non_manifold_edge_segments();
        // Welding is opt-in: PLY seams duplicate vertices on purpose, and
        // only the caller knows whether this mesh's duplicates are scan
        // noise. It runs first so later passes see the welded topology.
        meshready::RepairReport weld_report;
        if (weld_duplicates) {
            weld_report = meshready::weld_duplicate_points(mesh);
        }
        // Floating fragments have their own boundary loops, which hole
        // filling cannot patch; remove them first when asked, keeping only
        // the largest component, as the CLI does before filling.
        meshready::RepairReport remove_report;
        if (remove_floating) {
            remove_report = meshready::remove_small_components(mesh, 0, true);
        }
        // Non-manifold repair splits vertices but never deletes or adds
        // faces, and it runs before hole filling (which skips loops touching
        // non-manifold edges), matching the CLI order.
        meshready::RepairReport fix_report;
        if (fix_non_manifold) {
            fix_report = meshready::fix_non_manifold(mesh);
        }
        // Hole filling only appends faces, so indices below this count are the
        // faces that survived removal and non-manifold repair and anything
        // after them was added by this run.
        const int faces_before_repair = mesh.face_count();
        const meshready::RepairReport fill_report =
            meshready::fill_small_holes(mesh, max_boundary_edges);

        const meshready::MeshStats stats = mesh.stats();
        meshready::TriangleSoup soup = mesh.to_soup();
        const std::size_t original = static_cast<std::size_t>(faces_before_repair);
        if (soup.faces.size() < original) {
            throw std::runtime_error("repair removed faces; added flags cannot be assigned");
        }
        soup.face_added.assign(soup.faces.size(), 0);
        for (std::size_t index = original; index < soup.faces.size(); ++index) {
            soup.face_added[index] = 1;
        }

        const std::string output_name = repaired_filename(filename);
        const std::vector<unsigned char> ply =
            meshready::write_mesh_bytes(soup, meshready::MeshFormat::PlyBinaryLittleEndian);

        meshready::StatsReport report;
        report.input_path = filename;
        report.output_path = output_name;
        report.input_format = meshready::to_string(loaded.format);
        report.output_format =
            meshready::to_string(meshready::MeshFormat::PlyBinaryLittleEndian);
        report.stats = stats;
        report.degenerate_faces_skipped = mesh.skipped_degenerate_face_count();
        report.diagnosis = diagnosis;
        report.has_checklist = true;
        report.input_stats = input_stats;
        report.diagnosis_after = meshready::diagnose_duplicate_points(mesh);
        report.weld_duplicate_points_applied = weld_duplicates;
        report.weld_duplicate_points = weld_report;
        report.fill_holes_applied = true;
        report.fill_holes = fill_report;
        report.remove_small_components_applied = remove_floating;
        report.remove_small_components = remove_report;
        report.fix_non_manifold_applied = fix_non_manifold;
        report.fix_non_manifold = fix_report;

        emscripten::val result = emscripten::val::object();
        result.set("ok", true);
        result.set("error", std::string());
        result.set("reportJson", meshready::stats_report_json(report));
        result.set("ply", bytes_to_js(ply));
        result.set("outputName", output_name);
        const std::vector<meshready::EdgeSegment> after_segments =
            mesh.non_manifold_edge_segments();
        result.set("nonManifoldSegments", segments_to_js(after_segments));
        result.set("nonManifoldSegmentCount", static_cast<int>(after_segments.size()));
        result.set("nonManifoldEdgeCount", stats.non_manifold_edges);
        result.set("nonManifoldSegmentsTruncated",
                   stats.non_manifold_edges > static_cast<int>(after_segments.size()));
        result.set("beforeNonManifoldSegments", segments_to_js(before_segments));
        result.set("beforeNonManifoldSegmentCount", static_cast<int>(before_segments.size()));
        result.set("beforeNonManifoldEdgeCount", input_stats.non_manifold_edges);
        result.set("beforeNonManifoldSegmentsTruncated",
                   input_stats.non_manifold_edges > static_cast<int>(before_segments.size()));
        result.set("problemEdgeSegmentCap", meshready::kMaxProblemEdgeSegments);
        return result;
    } catch (const std::exception& error) {
        return failure(error.what());
    } catch (...) {
        return failure("repair failed");
    }
}

}  // namespace

int main() { return 0; }

EMSCRIPTEN_BINDINGS(meshready_wasm) {
    emscripten::function("repairMesh", &repair_mesh);
}
