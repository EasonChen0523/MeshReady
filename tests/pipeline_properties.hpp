#pragma once

// Properties that must hold for every input, shared by the seeded property
// test (tests/test_fuzz.cpp) and the libFuzzer target (fuzz/repair_fuzzer.cpp).
//
// Loading may reject an input with an exception. Once a mesh has loaded, the
// repair passes and the writers must succeed, apart from the documented refusal
// of a weld epsilon that is too large.

#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

namespace fuzzing {

// Not a std::exception on purpose: a handler for rejected input must never
// swallow it.
struct Violation {
    std::string message;
};

inline void require(bool condition, const std::string& message) {
    if (!condition) {
        throw Violation{message};
    }
}

struct PipelineOptions {
    bool weld = false;
    double epsilon = meshready::kDefaultDuplicateEpsilon;
    bool remove = false;
    int min_faces = 0;
    bool keep_largest = false;
    bool fix = false;
    bool fill = false;
    int max_boundary_edges = 0;
    bool fill_all = false;
};

// Equivalent command-line flags, for replaying a case with the CLI.
inline std::string cli_flags(const PipelineOptions& options) {
    std::string flags;
    if (options.weld) {
        flags += " --weld-duplicates " + std::to_string(options.epsilon);
    }
    if (options.remove) {
        flags += " --remove-small-components " + std::to_string(options.min_faces);
        flags += options.keep_largest ? " --keep-largest" : "";
    }
    flags += options.fix ? " --fix-non-manifold" : "";
    if (options.fill) {
        flags += " --fill-holes " + std::to_string(options.max_boundary_edges);
        flags += options.fill_all ? " --fill-all-boundaries" : "";
    }
    return flags;
}

inline bool same_soup(const meshready::TriangleSoup& a, const meshready::TriangleSoup& b) {
    return a.vertices == b.vertices && a.faces == b.faces;
}

// Load bytes. Returns false when they are rejected the way malformed input
// should be. Running out of memory or breaking a mesh invariant is a bug even
// though both arrive as a std::exception.
inline bool try_load(const std::vector<unsigned char>& bytes, const std::string& name,
                     meshready::LoadedMesh& loaded) {
    try {
        loaded = meshready::load_mesh_bytes(bytes, name);
        return true;
    } catch (const std::bad_alloc&) {
        throw Violation{"load ran out of memory"};
    } catch (const std::length_error& error) {
        throw Violation{std::string("load asked for an impossible size: ") + error.what()};
    } catch (const std::exception& error) {
        require(typeid(error) != typeid(std::logic_error),
                std::string("load broke an invariant: ") + error.what());
        require(error.what()[0] != '\0', "load rejected the input without a message");
        return false;
    }
}

// KNOWN ISSUE (float32_overflow in tests/test_known_issues.cpp): a finite
// double beyond the float32 range is written as inf. Remove this exclusion
// when that is fixed.
inline bool fits_float32(const meshready::TriangleSoup& soup) {
    const auto fits = [](double value) { return std::isfinite(static_cast<float>(value)); };
    for (const meshready::Vec3& p : soup.vertices) {
        if (!fits(p.x) || !fits(p.y) || !fits(p.z)) {
            return false;
        }
    }
    return true;
}

// KNOWN ISSUE (subnormal_ascii in tests/test_known_issues.cpp): the ASCII
// readers reject subnormal numbers, which the ASCII writers produce. Remove
// this exclusion when that is fixed.
inline bool has_subnormal(const meshready::TriangleSoup& soup) {
    const auto subnormal = [](double value) { return std::fpclassify(value) == FP_SUBNORMAL; };
    for (const meshready::Vec3& p : soup.vertices) {
        if (subnormal(p.x) || subnormal(p.y) || subnormal(p.z)) {
            return true;
        }
    }
    return false;
}

inline void check_stats(const meshready::HalfedgeMesh& mesh) {
    mesh.validate_invariants();
    const meshready::MeshStats stats = mesh.stats();
    require(stats.boundary_edges + stats.non_manifold_edges <= stats.edges, "edge kinds overlap");
    require(stats.edges <= 3LL * stats.faces, "more edges than face sides");
    require(stats.components <= stats.faces, "more components than faces");
    require(stats.boundary_loops <= stats.boundary_edges, "more loops than boundary edges");
    require((stats.faces == 0) == (stats.components == 0), "component count of an empty mesh");
}

inline void check_diagnosis(const meshready::HalfedgeMesh& mesh,
                            const meshready::DuplicatePointDiagnosis& found) {
    require(found.exact_duplicate_groups >= 0 && found.near_duplicate_groups >= 0 &&
                found.near_duplicate_vertices >= 0,
            "negative duplicate count");
    require(found.exact_duplicate_groups <= found.exact_duplicate_vertices,
            "more exact groups than redundant vertices");
    require(found.near_duplicate_groups <= found.near_duplicate_vertices,
            "more near groups than redundant vertices");
    require(static_cast<long long>(found.exact_duplicate_vertices) +
                    found.near_duplicate_vertices <=
                mesh.vertex_count(),
            "more duplicates than vertices");
    require(std::isfinite(found.median_edge_length) && found.median_edge_length >= 0,
            "median edge length is not a finite length");
}

// Write in every format and read back. PLY keeps the mesh index for index; STL
// keeps the faces, minus those that a shared position collapses.
inline void check_round_trips(const meshready::TriangleSoup& soup) {
    using meshready::MeshFormat;
    const bool float32 = fits_float32(soup);
    const bool ascii = !has_subnormal(soup);
    for (const MeshFormat format :
         {MeshFormat::PlyBinaryLittleEndianDouble, MeshFormat::PlyAscii,
          MeshFormat::PlyBinaryLittleEndian, MeshFormat::StlAscii, MeshFormat::StlBinary}) {
        const std::string name = meshready::to_string(format);
        const std::vector<unsigned char> bytes = meshready::write_mesh_bytes(soup, format);
        if ((format == MeshFormat::PlyBinaryLittleEndian || format == MeshFormat::StlBinary) &&
            !float32) {
            continue;
        }
        if ((format == MeshFormat::PlyAscii || format == MeshFormat::StlAscii) && !ascii) {
            continue;
        }
        const bool stl = meshready::is_stl(format);
        meshready::LoadedMesh back;
        require(try_load(bytes, stl ? "back.stl" : "back.ply", back), name + ": cannot be reloaded");
        require(back.format == format, name + ": reloaded as another format");
        if (stl) {
            require(back.mesh.face_count() + back.mesh.skipped_degenerate_face_count() ==
                        static_cast<int>(soup.faces.size()),
                    name + ": reload lost faces");
            continue;
        }
        meshready::TriangleSoup expected = soup;
        if (format == MeshFormat::PlyBinaryLittleEndian) {
            for (meshready::Vec3& p : expected.vertices) {
                p = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
            }
        }
        require(same_soup(back.mesh.to_soup(), expected), name + ": reload changed the mesh");
    }
}

inline void check_loaded_mesh(const meshready::LoadedMesh& loaded, const PipelineOptions& options) {
    using namespace meshready;
    HalfedgeMesh mesh = loaded.mesh;
    StatsReport report;
    report.has_checklist = true;

    const TriangleSoup input = mesh.to_soup();
    for (const Vec3& p : input.vertices) {
        require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z),
                "a non-finite coordinate was loaded");
    }
    check_stats(mesh);
    report.input_stats = mesh.stats();
    report.diagnosis = diagnose_duplicate_points(mesh, options.epsilon);
    check_diagnosis(mesh, report.diagnosis);
    require(same_soup(mesh.to_soup(), input), "the diagnosis changed the mesh");

    if (options.weld) {
        const bool too_large = report.diagnosis.epsilon_check == EpsilonCheck::TooLarge;
        bool refused = false;
        try {
            report.weld_duplicate_points = weld_duplicate_points(mesh, options.epsilon);
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        require(refused == too_large, "welding disagrees with the epsilon check");
        if (refused) {
            require(same_soup(mesh.to_soup(), input), "a refused weld changed the mesh");
        } else {
            const RepairReport& weld = report.weld_duplicate_points;
            report.weld_duplicate_points_applied = true;
            require(weld.vertices_merged == report.diagnosis.exact_duplicate_vertices +
                                                report.diagnosis.near_duplicate_vertices,
                    "the diagnosis did not predict the weld");
            require(mesh.vertex_count() == static_cast<int>(input.vertices.size()) - weld.vertices_merged,
                    "weld vertex count");
            require(mesh.face_count() == static_cast<int>(input.faces.size()) - weld.faces_removed -
                                             weld.duplicate_faces_removed,
                    "weld face count");
            require(diagnose_duplicate_points(mesh, 0).exact_duplicate_vertices == 0,
                    "exact duplicates left after welding");
            check_stats(mesh);
        }
    }

    if (options.remove) {
        const MeshStats before = mesh.stats();
        const RepairReport removed =
            remove_small_components(mesh, options.min_faces, options.keep_largest);
        report.remove_small_components_applied = true;
        report.remove_small_components = removed;
        require(mesh.face_count() == before.faces - removed.faces_removed, "removal face count");
        require(mesh.component_count() == before.components - removed.components_removed,
                "removal component count");
        require(!options.keep_largest || mesh.component_count() == (before.faces > 0 ? 1 : 0),
                "keep largest did not keep exactly one component");
        check_stats(mesh);
    }

    if (options.fix) {
        const MeshStats before = mesh.stats();
        const RepairReport fixed = fix_non_manifold(mesh);
        report.fix_non_manifold_applied = true;
        report.fix_non_manifold = fixed;
        require(mesh.face_count() == before.faces, "fixing changed the face count");
        require(mesh.non_manifold_edge_count() == 0, "non-manifold edges left after fixing");
        require(fixed.non_manifold_edges_fixed == before.non_manifold_edges, "fixed edge count");
        const TriangleSoup once = mesh.to_soup();
        fix_non_manifold(mesh);
        require(same_soup(mesh.to_soup(), once), "fixing twice is not the same as fixing once");
        check_stats(mesh);
    }

    if (options.fill) {
        const MeshStats before = mesh.stats();
        const RepairReport fill =
            fill_small_holes(mesh, options.max_boundary_edges, options.fill_all);
        report.fill_holes_applied = true;
        report.fill_holes = fill;
        require(fill.boundary_loops_found == before.boundary_loops, "fill loop count");
        require(fill.holes_filled + fill.holes_skipped + fill.edge_strips_removed == fill.boundary_loops_found,
                "a loop was neither filled, skipped nor opened");
        require(mesh.face_count() ==
                    before.faces - fill.rim_spike_faces_removed - fill.rim_flap_faces_removed - fill.rim_fold_faces_removed - fill.edge_strip_faces_removed +
                        fill.faces_added,
                "fill face count");
        require(static_cast<int>(fill.edge_strips.size()) == fill.edge_strips_removed, "edge strip list");
        require(fill.faces_added >= fill.holes_filled, "a filled hole without faces");
        require(mesh.non_manifold_edge_count() == before.non_manifold_edges,
                "filling changed the non-manifold edges");
        int marked = 0;
        for (const unsigned char flag : added_face_flags(mesh, fill)) {
            marked += flag;
        }
        require(marked == fill.faces_added, "added flags do not match the report");
        check_stats(mesh);
    }

    report.stats = mesh.stats();
    report.diagnosis_after = diagnose_duplicate_points(mesh, options.epsilon);
    check_diagnosis(mesh, report.diagnosis_after);
    const std::string json = stats_report_json(report);
    require(json.find("nan") == std::string::npos && json.find("inf") == std::string::npos,
            "the report contains a number JSON does not allow");
    check_round_trips(mesh.to_soup());
}

// The whole tool on one file. Returns false when the input was rejected.
inline bool check_file(const std::vector<unsigned char>& bytes, const std::string& name,
                       const PipelineOptions& options) {
    meshready::LoadedMesh loaded;
    if (!try_load(bytes, name, loaded)) {
        return false;
    }
    try {
        check_loaded_mesh(loaded, options);
    } catch (const std::exception& error) {
        throw Violation{std::string("unexpected exception after loading: ") + error.what()};
    }
    return true;
}

}  // namespace fuzzing
