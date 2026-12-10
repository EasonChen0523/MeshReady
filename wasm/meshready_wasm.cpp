// Browser entry point for meshready_core.
//
// This is the only file that includes Emscripten. The core library stays on
// the C++17 standard library; Emscripten is the compiler that produces the
// WebAssembly module, not a mesh library. The function below is the same
// pipeline as the CLI with --fill-holes and --mark-added, and it always
// writes binary little-endian PLY.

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

std::vector<unsigned char> bytes_from_js(const emscripten::val& input) {
    if (input.isNull() || input.isUndefined()) {
        throw std::runtime_error("mesh bytes are missing");
    }
    emscripten::val view = input;
    if (input["length"].isUndefined()) {
        view = emscripten::val::global("Uint8Array").new_(input);
    }
    const std::size_t length = view["length"].as<std::size_t>();
    std::vector<unsigned char> bytes(length);
    if (length == 0) {
        return bytes;
    }
    emscripten::val memory(emscripten::typed_memory_view(bytes.size(), bytes.data()));
    memory.call<void>("set", view);
    return bytes;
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
    return result;
}

emscripten::val repair_mesh(const emscripten::val& input, const std::string& filename,
                            int max_boundary_edges) {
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
        const std::vector<unsigned char> bytes = bytes_from_js(input);
        meshready::LoadedMesh loaded = meshready::load_mesh_bytes(bytes, filename);
        meshready::HalfedgeMesh mesh = std::move(loaded.mesh);
        // Hole filling only appends faces, so indices below this count are the
        // input faces and anything after them was added by this run.
        const int faces_before_repair = mesh.face_count();
        const meshready::RepairReport fill_report =
            meshready::fill_small_holes(mesh, max_boundary_edges);
        (void)meshready::remove_small_components(mesh, 0, false);
        (void)meshready::fix_non_manifold(mesh);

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
        report.fill_holes_applied = true;
        report.fill_holes = fill_report;

        emscripten::val result = emscripten::val::object();
        result.set("ok", true);
        result.set("error", std::string());
        result.set("reportJson", meshready::stats_report_json(report));
        result.set("ply", bytes_to_js(ply));
        result.set("outputName", output_name);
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
