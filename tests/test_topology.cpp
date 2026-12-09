#include "check.hpp"
#include "synthetic.hpp"

#include "meshready/halfedge_mesh.hpp"
#include "meshready/io.hpp"
#include "meshready/repair.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using meshready::HalfedgeMesh;
using meshready::MeshStats;
using meshready::TriangleSoup;

void expect_stats(const HalfedgeMesh& mesh, int vertices, int faces, int edges, int loops,
                  int components, int non_manifold, const char* file, int line) {
    const MeshStats stats = mesh.stats();
    expect_eq(stats.vertices, vertices, "vertices", file, line);
    expect_eq(stats.faces, faces, "faces", file, line);
    expect_eq(stats.edges, edges, "edges", file, line);
    expect_eq(stats.boundary_loops, loops, "boundary_loops", file, line);
    expect_eq(stats.components, components, "components", file, line);
    expect_eq(stats.non_manifold_edges, non_manifold, "non_manifold_edges", file, line);
}

#define EXPECT_STATS(mesh, v, f, e, loops, components, nm) \
    expect_stats((mesh), (v), (f), (e), (loops), (components), (nm), __FILE__, __LINE__)

void expect_loops(const HalfedgeMesh& mesh, std::vector<int> expected) {
    std::vector<int> got = mesh.boundary_loop_lengths();
    std::sort(got.begin(), got.end());
    std::sort(expected.begin(), expected.end());
    if (got != expected) {
        std::cerr << "boundary loop lengths";
        for (int length : got) {
            std::cerr << ' ' << length;
        }
        std::cerr << " expected";
        for (int length : expected) {
            std::cerr << ' ' << length;
        }
        std::cerr << "\n";
        ++g_failures;
    }
}

void test_empty_and_triangle() {
    const HalfedgeMesh empty = HalfedgeMesh::from_soup(TriangleSoup{}, false);
    EXPECT_STATS(empty, 0, 0, 0, 0, 0, 0);
    EXPECT_EQ(empty.boundary_edge_count(), 0);

    const HalfedgeMesh triangle = HalfedgeMesh::from_soup(make_single_triangle(), false);
    EXPECT_STATS(triangle, 3, 1, 3, 1, 1, 0);
    expect_loops(triangle, {3});
    EXPECT_EQ(triangle.boundary_edge_count(), 3);
}

void test_closed_shapes() {
    const HalfedgeMesh tetra = HalfedgeMesh::from_soup(make_tetrahedron(), false);
    EXPECT_STATS(tetra, 4, 4, 6, 0, 1, 0);
    EXPECT_EQ(tetra.stats().vertices - tetra.stats().edges + tetra.stats().faces, 2);
    EXPECT(tetra.non_manifold_edges().empty());

    const HalfedgeMesh cube = HalfedgeMesh::from_soup(make_cube(), false);
    EXPECT_STATS(cube, 8, 12, 18, 0, 1, 0);
    EXPECT_EQ(cube.stats().vertices - cube.stats().edges + cube.stats().faces, 2);
}

void test_boundaries() {
    const HalfedgeMesh open_cube = HalfedgeMesh::from_soup(make_open_cube(), false);
    EXPECT_STATS(open_cube, 8, 10, 17, 1, 1, 0);
    expect_loops(open_cube, {4});
    EXPECT_EQ(open_cube.boundary_edge_count(), 4);
    EXPECT_EQ(open_cube.stats().vertices - open_cube.stats().edges + open_cube.stats().faces, 1);

    const HalfedgeMesh tube = HalfedgeMesh::from_soup(make_open_tube(), false);
    EXPECT_STATS(tube, 8, 8, 16, 2, 1, 0);
    expect_loops(tube, {4, 4});
    EXPECT_EQ(tube.boundary_edge_count(), 8);
    EXPECT_EQ(tube.stats().vertices - tube.stats().edges + tube.stats().faces, 0);
}

void test_components() {
    const HalfedgeMesh separate = HalfedgeMesh::from_soup(make_two_triangles(), false);
    EXPECT_STATS(separate, 6, 2, 6, 2, 2, 0);
    expect_loops(separate, {3, 3});

    const HalfedgeMesh touching = HalfedgeMesh::from_soup(make_vertex_touching_triangles(), false);
    EXPECT_STATS(touching, 5, 2, 6, 2, 2, 0);
    expect_loops(touching, {3, 3});
}

void test_nonmanifold() {
    const HalfedgeMesh fan = HalfedgeMesh::from_soup(make_nonmanifold_fan(), false);
    EXPECT_STATS(fan, 5, 3, 7, 0, 1, 1);
    EXPECT_EQ(fan.boundary_edge_count(), 6);
    expect_loops(fan, {});
    const auto edges = fan.non_manifold_edges();
    EXPECT_EQ(edges.size(), std::size_t{1});
    if (!edges.empty()) {
        EXPECT_EQ(edges[0].v0, 0);
        EXPECT_EQ(edges[0].v1, 1);
        EXPECT_EQ(edges[0].face_count, 3);
    }

    const HalfedgeMesh same_direction = HalfedgeMesh::from_soup(make_same_direction_pair(), false);
    EXPECT_STATS(same_direction, 4, 2, 5, 0, 1, 1);
    EXPECT_EQ(same_direction.boundary_edge_count(), 4);
    const auto paired = same_direction.non_manifold_edges();
    EXPECT_EQ(paired.size(), std::size_t{1});
    if (!paired.empty()) {
        EXPECT_EQ(paired[0].v0, 0);
        EXPECT_EQ(paired[0].v1, 1);
        EXPECT_EQ(paired[0].face_count, 2);
    }
}

void test_weld() {
    const TriangleSoup tetra = make_tetrahedron();
    TriangleSoup duplicated;
    for (const std::array<int, 3>& face : tetra.faces) {
        const int base = static_cast<int>(duplicated.vertices.size());
        for (int corner = 0; corner < 3; ++corner) {
            duplicated.vertices.push_back(tetra.vertices[static_cast<std::size_t>(face[static_cast<std::size_t>(corner)])]);
        }
        duplicated.faces.push_back({base, base + 1, base + 2});
    }

    const HalfedgeMesh separate = HalfedgeMesh::from_soup(duplicated, false);
    EXPECT_STATS(separate, 12, 4, 12, 4, 4, 0);

    const HalfedgeMesh welded = HalfedgeMesh::from_soup(duplicated, true);
    EXPECT_STATS(welded, 4, 4, 6, 0, 1, 0);

    TriangleSoup signed_zero;
    signed_zero.vertices = {{0.0, 0.0, 0.0}, {-0.0, -0.0, -0.0}, {1, 0, 0}, {0, 1, 0}};
    signed_zero.faces = {{0, 2, 3}};
    // The duplicate origin is unreferenced, so reference both signs.
    signed_zero.faces.push_back({1, 3, 2});
    const HalfedgeMesh merged = HalfedgeMesh::from_soup(signed_zero, true);
    EXPECT_EQ(merged.vertex_count(), 3);
}

void test_degenerate_and_errors() {
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    soup.faces = {{0, 1, 2}, {0, 0, 1}, {1, 1, 1}};
    const HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_STATS(mesh, 3, 1, 3, 1, 1, 0);
    EXPECT_EQ(mesh.skipped_degenerate_face_count(), 2);

    bool bad_index = false;
    try {
        TriangleSoup broken;
        broken.vertices = {{0, 0, 0}};
        broken.faces = {{0, 1, 2}};
        (void)HalfedgeMesh::from_soup(broken, false);
    } catch (const std::invalid_argument&) {
        bad_index = true;
    }
    EXPECT(bad_index);

    bool non_finite = false;
    try {
        TriangleSoup broken;
        broken.vertices = {{std::numeric_limits<double>::quiet_NaN(), 0, 0}, {1, 0, 0}, {0, 1, 0}};
        broken.faces = {{0, 1, 2}};
        (void)HalfedgeMesh::from_soup(broken, false);
    } catch (const std::invalid_argument&) {
        non_finite = true;
    }
    EXPECT(non_finite);
}

void test_fixtures() {
    const std::string root = MESHREADY_SOURCE_DIR;
    const auto tetra = meshready::load_mesh(root + "/data/synthetic/tetrahedron.stl");
    const HalfedgeMesh expected = HalfedgeMesh::from_soup(make_tetrahedron(), true);
    EXPECT(tetra.format == meshready::MeshFormat::StlAscii);
    EXPECT(tetra.mesh.stats() == expected.stats());
    EXPECT(tetra.mesh.to_soup().vertices == expected.to_soup().vertices);
    EXPECT(tetra.mesh.to_soup().faces == expected.to_soup().faces);

    const auto separate = meshready::load_mesh(root + "/data/synthetic/two_triangles.ply");
    EXPECT(separate.format == meshready::MeshFormat::PlyAscii);
    EXPECT(separate.mesh.to_soup().vertices == make_two_triangles().vertices);
    EXPECT(separate.mesh.to_soup().faces == make_two_triangles().faces);
    EXPECT_STATS(separate.mesh, 6, 2, 6, 2, 2, 0);

    const auto fan = meshready::load_mesh(root + "/data/synthetic/nonmanifold_fan.stl");
    const HalfedgeMesh expected_fan = HalfedgeMesh::from_soup(make_nonmanifold_fan(), true);
    EXPECT(fan.format == meshready::MeshFormat::StlAscii);
    EXPECT(fan.mesh.stats() == expected_fan.stats());
    EXPECT_STATS(fan.mesh, 5, 3, 7, 0, 1, 1);
}

void test_repair_stubs() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_nonmanifold_fan(), false);
    const auto before = mesh.to_soup();
    const auto stats_before = mesh.stats();
    const auto holes = meshready::fill_small_holes(mesh, 8);
    const auto removed = meshready::remove_small_components(mesh, 10, true);
    const auto fixed = meshready::fix_non_manifold(mesh);
    EXPECT_EQ(holes.holes_filled, 0);
    EXPECT_EQ(holes.faces_added, 0);
    EXPECT_EQ(removed.components_removed, 0);
    EXPECT_EQ(removed.faces_removed, 0);
    EXPECT_EQ(fixed.non_manifold_edges_fixed, 0);
    EXPECT(mesh.stats() == stats_before);
    EXPECT(mesh.to_soup().vertices == before.vertices);
    EXPECT(mesh.to_soup().faces == before.faces);
}

}  // namespace

int main() {
    test_empty_and_triangle();
    test_closed_shapes();
    test_boundaries();
    test_components();
    test_nonmanifold();
    test_weld();
    test_degenerate_and_errors();
    test_fixtures();
    test_repair_stubs();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
