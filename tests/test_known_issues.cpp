// Minimal reproducers for problems the fuzz tests found and that are not fixed
// yet. Each one prints "KNOWN ISSUE PRESENT" while the problem is there, and
// CTest requires that line, so fixing the problem makes the test fail. Then
// turn the reproducer into an ordinary test and remove the matching "KNOWN
// ISSUE" exclusion from the fuzz tests. See fuzz/README.md.
#include "meshready/io.hpp"
#include "meshready/repair.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

using meshready::HalfedgeMesh;
using meshready::MeshFormat;
using meshready::TriangleSoup;

double seconds(const std::function<void()>& work) {
    double best = std::numeric_limits<double>::infinity();
    for (int repeat = 0; repeat < 3; ++repeat) {
        const auto start = std::chrono::steady_clock::now();
        work();
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        best = std::min(best, elapsed.count());
    }
    return best;
}

bool much_slower(double slow, double fast) {
    std::cout << slow << " s against " << fast << " s\n";
    return slow > 5 * fast;
}

bool reloads(const TriangleSoup& soup, MeshFormat format) {
    const std::vector<unsigned char> bytes = meshready::write_mesh_bytes(soup, format);
    try {
        meshready::load_mesh_bytes(bytes, meshready::is_stl(format) ? "a.stl" : "a.ply");
        return true;
    } catch (const std::exception& error) {
        std::cout << meshready::to_string(format) << ": " << error.what() << "\n";
        return false;
    }
}

// One coordinate far from the rest makes the duplicate search compare every
// pair of points: the grid is widened to fit the outlier, so all other points
// share one cell. They are shuffled because a bounding box check still saves
// points that arrive in sorted order. The diagnosis always runs, so no flag avoids it.
bool far_outlier_is_quadratic() {
    TriangleSoup soup;
    for (int index = 0; index < 10000; ++index) {
        soup.vertices.push_back({static_cast<double>(index * 7919 % 10000), 0, 0});
    }
    const HalfedgeMesh plain = HalfedgeMesh::from_soup(soup, false);
    soup.vertices.push_back({1e30, 0, 0});
    const HalfedgeMesh outlier = HalfedgeMesh::from_soup(soup, false);
    return much_slower(seconds([&] { meshready::diagnose_duplicate_points(outlier); }),
                       seconds([&] { meshready::diagnose_duplicate_points(plain); }));
}

// boundary_loops() allocates and clears one byte per mesh vertex for every
// loop, so time grows with loops times vertices. stats() always calls it.
bool many_loops_are_quadratic() {
    const auto loose_triangles = [](int count) {
        TriangleSoup soup;
        soup.vertices.resize(300000);  // the same for both, used or not
        for (int face = 0; face < count; ++face) {
            soup.faces.push_back({3 * face, 3 * face + 1, 3 * face + 2});
        }
        return HalfedgeMesh::from_soup(soup, false);
    };
    const HalfedgeMesh one = loose_triangles(1);
    const HalfedgeMesh many = loose_triangles(5000);
    return much_slower(seconds([&] { many.boundary_loops(); }),
                       seconds([&] { one.boundary_loops(); }));
}

// A finite double beyond the float32 range is written as inf, and the tool
// reports success although nothing can read the file back.
bool float32_overflow_is_written() {
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1e39, 0, 0}, {0, 1, 0}};
    soup.faces = {{0, 1, 2}};
    const bool ply = reloads(soup, MeshFormat::PlyBinaryLittleEndian);
    const bool stl = reloads(soup, MeshFormat::StlBinary);
    return !ply || !stl;
}

// std::stod reports a subnormal number as out of range, so the ASCII readers
// reject files the ASCII writers produce.
bool subnormal_ascii_is_rejected() {
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1e-310, 0, 0}, {0, 1, 0}};
    soup.faces = {{0, 1, 2}};
    const bool ply = reloads(soup, MeshFormat::PlyAscii);
    const bool stl = reloads(soup, MeshFormat::StlAscii);
    return !ply || !stl;
}

// An ASCII STL cut between two facets has no "endsolid", yet loads as a
// smaller mesh without an error.
bool truncated_ascii_stl_is_accepted() {
    const std::string text =
        "solid s\n"
        "facet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\n"
        "endloop\nendfacet\n"
        "fac";
    try {
        const meshready::LoadedMesh loaded = meshready::load_mesh_bytes(
            std::vector<unsigned char>(text.begin(), text.end()), "cut.stl");
        std::cout << "accepted with " << loaded.mesh.face_count() << " face\n";
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string name = argc > 1 ? argv[1] : "";
    bool present = false;
    if (name == "far_outlier") {
        present = far_outlier_is_quadratic();
    } else if (name == "many_loops") {
        present = many_loops_are_quadratic();
    } else if (name == "float32_overflow") {
        present = float32_overflow_is_written();
    } else if (name == "subnormal_ascii") {
        present = subnormal_ascii_is_rejected();
    } else if (name == "truncated_ascii_stl") {
        present = truncated_ascii_stl_is_accepted();
    } else {
        std::cerr << "unknown issue '" << name << "'\n";
        return 2;
    }
    std::cout << (present ? "KNOWN ISSUE PRESENT\n"
                          : "fixed: make this an ordinary test and drop the exclusions\n");
    return 0;
}
