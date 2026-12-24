#include "check.hpp"
#include "synthetic.hpp"

#include "meshready/halfedge_mesh.hpp"
#include "meshready/io.hpp"
#include "meshready/repair.hpp"
#include "meshready/report.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using meshready::HalfedgeMesh;
using meshready::MeshStats;
using meshready::TriangleSoup;
using meshready::Vec3;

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

void test_nonmanifold_edge_segments_and_closed_shell() {
    // The fan's shared edge 0-1 is the one pink segment, with the exact
    // endpoint positions and its incident-face count.
    const HalfedgeMesh fan = HalfedgeMesh::from_soup(make_nonmanifold_fan(), false);
    const auto segments = fan.non_manifold_edge_segments();
    EXPECT_EQ(segments.size(), std::size_t{1});
    if (!segments.empty()) {
        EXPECT(segments[0].a == Vec3({0, 0, 0}));
        EXPECT(segments[0].b == Vec3({1, 0, 0}));
        EXPECT_EQ(segments[0].face_count, 3);
    }
    // The cap stops the drawn list without changing the exact count;
    // zero and negative caps draw nothing.
    EXPECT(fan.non_manifold_edge_segments(0).empty());
    EXPECT(fan.non_manifold_edge_segments(-5).empty());
    EXPECT_EQ(fan.non_manifold_edge_count(), 1);
    EXPECT_EQ(fan.stats().boundary_edges, 6);

    // A same-direction pair is non-manifold too, so it is extracted.
    const HalfedgeMesh same_direction = HalfedgeMesh::from_soup(make_same_direction_pair(), false);
    const auto paired_segments = same_direction.non_manifold_edge_segments();
    EXPECT_EQ(paired_segments.size(), std::size_t{1});
    if (!paired_segments.empty()) {
        EXPECT_EQ(paired_segments[0].face_count, 2);
    }

    // Closed shell: faces, no boundary loops, no non-manifold edges.
    const HalfedgeMesh tetra = HalfedgeMesh::from_soup(make_tetrahedron(), false);
    EXPECT(meshready::is_closed_shell(tetra.stats()));
    EXPECT(tetra.non_manifold_edge_segments().empty());
    EXPECT_EQ(tetra.stats().boundary_edges, 0);
    const HalfedgeMesh triangle = HalfedgeMesh::from_soup(make_single_triangle(), false);
    EXPECT(!meshready::is_closed_shell(triangle.stats()));
    EXPECT(!meshready::is_closed_shell(fan.stats()));
    const HalfedgeMesh empty = HalfedgeMesh::from_soup(TriangleSoup{}, false);
    EXPECT(!meshready::is_closed_shell(empty.stats()));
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

// Open cube (10 faces) plus one stray triangle far away: the stray is the
// only component smaller than 2 faces.
TriangleSoup make_open_cube_with_stray() {
    TriangleSoup soup = make_open_cube();
    soup.vertices.push_back(Vec3{5, 5, 5});
    soup.vertices.push_back(Vec3{6, 5, 5});
    soup.vertices.push_back(Vec3{5, 6, 5});
    soup.faces.push_back({8, 9, 10});
    return soup;
}

void test_remove_small_components_two_triangles() {
    const std::string root = MESHREADY_SOURCE_DIR;
    const auto loaded = meshready::load_mesh(root + "/data/synthetic/two_triangles.ply");
    HalfedgeMesh removed_all = loaded.mesh;
    const auto all = meshready::remove_small_components(removed_all, 2, false);
    EXPECT_EQ(all.components_removed, 2);
    EXPECT_EQ(all.faces_removed, 2);
    EXPECT_STATS(removed_all, 0, 0, 0, 0, 0, 0);
    EXPECT_EQ(removed_all.to_soup().vertices.size(), std::size_t{0});
    EXPECT_EQ(removed_all.to_soup().faces.size(), std::size_t{0});

    HalfedgeMesh kept_one = loaded.mesh;
    const auto kept = meshready::remove_small_components(kept_one, 2, true);
    EXPECT_EQ(kept.components_removed, 1);
    EXPECT_EQ(kept.faces_removed, 1);
    EXPECT_STATS(kept_one, 3, 1, 3, 1, 1, 0);
    // Tie between two 1-face components goes to the lowest face index.
    EXPECT(kept_one.to_soup().faces[0] == make_two_triangles().faces[0]);
}

void test_remove_small_components_keeps_large() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_open_cube_with_stray(), false);
    EXPECT_STATS(mesh, 11, 11, 20, 2, 2, 0);
    const auto removed = meshready::remove_small_components(mesh, 2, false);
    EXPECT_EQ(removed.components_removed, 1);
    EXPECT_EQ(removed.faces_removed, 1);
    EXPECT_STATS(mesh, 8, 10, 17, 1, 1, 0);
    // Only the stray triangle's vertices are gone; the cube is untouched.
    EXPECT(mesh.to_soup().vertices == make_open_cube().vertices);
    EXPECT(mesh.to_soup().faces == make_open_cube().faces);

    HalfedgeMesh untouched = HalfedgeMesh::from_soup(make_open_cube_with_stray(), false);
    const auto none = meshready::remove_small_components(untouched, 1, false);
    EXPECT_EQ(none.components_removed, 0);
    EXPECT_EQ(none.faces_removed, 0);
    EXPECT_STATS(untouched, 11, 11, 20, 2, 2, 0);
}

void test_remove_small_components_vertex_touching() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_vertex_touching_triangles(), false);
    EXPECT_STATS(mesh, 5, 2, 6, 2, 2, 0);
    const auto removed = meshready::remove_small_components(mesh, 2, true);
    EXPECT_EQ(removed.components_removed, 1);
    EXPECT_EQ(removed.faces_removed, 1);
    EXPECT_STATS(mesh, 3, 1, 3, 1, 1, 0);
    EXPECT(mesh.to_soup().faces[0] == make_vertex_touching_triangles().faces[0]);
}

void test_remove_small_components_empty() {
    HalfedgeMesh empty = HalfedgeMesh::from_soup(TriangleSoup{}, false);
    const auto removed = meshready::remove_small_components(empty, 2, false);
    EXPECT_EQ(removed.components_removed, 0);
    EXPECT_EQ(removed.faces_removed, 0);
    EXPECT_STATS(empty, 0, 0, 0, 0, 0, 0);
    const auto kept = meshready::remove_small_components(empty, 2, true);
    EXPECT_EQ(kept.components_removed, 0);
    EXPECT_EQ(kept.faces_removed, 0);
}

void test_remove_then_fill() {
    // Removal runs before hole filling: the stray is gone, then the cube's
    // 4-edge hole is filled, and filling after removal is not a no-op crash
    // on the rebuilt mesh.
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_open_cube_with_stray(), false);
    const auto removed = meshready::remove_small_components(mesh, 2, false);
    EXPECT_EQ(removed.faces_removed, 1);
    const auto filled = meshready::fill_small_holes(mesh, 4);
    EXPECT_EQ(filled.holes_filled, 1);
    EXPECT_EQ(filled.faces_added, 2);
    EXPECT_STATS(mesh, 8, 12, 18, 0, 1, 0);

    // Removing everything leaves an empty mesh; filling it is a no-op.
    HalfedgeMesh gone = HalfedgeMesh::from_soup(make_two_triangles(), false);
    (void)meshready::remove_small_components(gone, 2, false);
    EXPECT_EQ(gone.face_count(), 0);
    const auto no_holes = meshready::fill_small_holes(gone, 8);
    EXPECT_EQ(no_holes.holes_filled, 0);
    EXPECT_EQ(no_holes.faces_added, 0);
    EXPECT_EQ(gone.face_count(), 0);
}

// Splitting only duplicates coordinates: the set of distinct coordinates
// must be unchanged, and each coordinate must appear at least as often
// afterwards as before (extra copies are the splits).
void expect_same_geometry_multiset(const TriangleSoup& before, const TriangleSoup& after) {
    const auto counts = [](const std::vector<Vec3>& vertices) {
        std::map<std::array<double, 3>, int> tally;
        for (const Vec3& vertex : vertices) {
            ++tally[{vertex.x, vertex.y, vertex.z}];
        }
        return tally;
    };
    const auto before_counts = counts(before.vertices);
    const auto after_counts = counts(after.vertices);
    bool ok = before_counts.size() == after_counts.size();
    if (ok) {
        for (const auto& entry : before_counts) {
            const auto found = after_counts.find(entry.first);
            if (found == after_counts.end() || found->second < entry.second) {
                ok = false;
                break;
            }
        }
    }
    if (!ok) {
        std::cerr << "geometry multiset differs: before " << before.vertices.size() << " vertices, after "
                  << after.vertices.size() << "\n";
        ++g_failures;
    }
}

void test_fix_non_manifold_fan() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_nonmanifold_fan(), false);
    EXPECT_STATS(mesh, 5, 3, 7, 0, 1, 1);
    const TriangleSoup before = mesh.to_soup();
    const auto fixed = meshready::fix_non_manifold(mesh);
    EXPECT_EQ(fixed.non_manifold_edges_fixed, 1);
    // Three faces shared one edge; each face gets its own copies of both
    // endpoints, so the mesh becomes three isolated triangles.
    EXPECT_STATS(mesh, 9, 3, 9, 3, 3, 0);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    expect_same_geometry_multiset(before, mesh.to_soup());
    // A second call is a no-op.
    const auto stats_after = mesh.stats();
    const TriangleSoup soup_after = mesh.to_soup();
    const auto again = meshready::fix_non_manifold(mesh);
    EXPECT_EQ(again.non_manifold_edges_fixed, 0);
    EXPECT(mesh.stats() == stats_after);
    EXPECT(mesh.to_soup().vertices == soup_after.vertices);
    EXPECT(mesh.to_soup().faces == soup_after.faces);
}

void test_fix_non_manifold_same_direction() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_same_direction_pair(), false);
    EXPECT_STATS(mesh, 4, 2, 5, 0, 1, 1);
    const TriangleSoup before = mesh.to_soup();
    const auto fixed = meshready::fix_non_manifold(mesh);
    EXPECT_EQ(fixed.non_manifold_edges_fixed, 1);
    // The two faces used edge 0-1 in the same direction, so they no longer
    // share it: two isolated triangles.
    EXPECT_STATS(mesh, 6, 2, 6, 2, 2, 0);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    expect_same_geometry_multiset(before, mesh.to_soup());
    const auto again = meshready::fix_non_manifold(mesh);
    EXPECT_EQ(again.non_manifold_edges_fixed, 0);
    EXPECT_STATS(mesh, 6, 2, 6, 2, 2, 0);
}

void test_fix_non_manifold_manifold_unchanged() {
    HalfedgeMesh tetra = HalfedgeMesh::from_soup(make_tetrahedron(), false);
    const auto tetra_stats = tetra.stats();
    const TriangleSoup tetra_soup = tetra.to_soup();
    const auto tetra_fixed = meshready::fix_non_manifold(tetra);
    EXPECT_EQ(tetra_fixed.non_manifold_edges_fixed, 0);
    EXPECT(tetra.stats() == tetra_stats);
    EXPECT(tetra.to_soup().vertices == tetra_soup.vertices);
    EXPECT(tetra.to_soup().faces == tetra_soup.faces);

    HalfedgeMesh cube = HalfedgeMesh::from_soup(make_cube(), false);
    const auto cube_stats = cube.stats();
    const TriangleSoup cube_soup = cube.to_soup();
    const auto cube_fixed = meshready::fix_non_manifold(cube);
    EXPECT_EQ(cube_fixed.non_manifold_edges_fixed, 0);
    EXPECT(cube.stats() == cube_stats);
    EXPECT(cube.to_soup().vertices == cube_soup.vertices);
    EXPECT(cube.to_soup().faces == cube_soup.faces);
}

// Performance regression test: splitting used to scan every edge at every
// vertex, which took about a minute on this 80,000-face grid. It now takes a
// fraction of a second; the bound is generous so slow machines and sanitizer
// builds pass, but the quadratic version does not. Fins on interior edges,
// far enough apart not to share a vertex, are the only non-manifold geometry,
// so each one must split off alone and leave the sheet whole.
void test_fix_non_manifold_large_mesh() {
    constexpr int kCells = 200;
    constexpr int kFins = 20;
    TriangleSoup soup;
    for (int j = 0; j <= kCells; ++j) {
        for (int i = 0; i <= kCells; ++i) {
            soup.vertices.push_back(Vec3{static_cast<double>(i), static_cast<double>(j), 0});
        }
    }
    const auto index_of = [](int i, int j) { return j * (kCells + 1) + i; };
    for (int j = 0; j < kCells; ++j) {
        for (int i = 0; i < kCells; ++i) {
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j), index_of(i + 1, j + 1)});
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j + 1), index_of(i, j + 1)});
        }
    }
    const int sheet_faces = static_cast<int>(soup.faces.size());
    const int sheet_vertices = static_cast<int>(soup.vertices.size());
    for (int fin = 0; fin < kFins; ++fin) {
        const int i = 5 + fin * 9;
        const int tip = static_cast<int>(soup.vertices.size());
        soup.vertices.push_back(Vec3{i + 0.5, 100, 1});
        soup.faces.push_back({index_of(i, 100), index_of(i + 1, 100), tip});
    }
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_EQ(mesh.non_manifold_edge_count(), kFins);

    const auto start = std::chrono::steady_clock::now();
    const auto fixed = meshready::fix_non_manifold(mesh);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    std::cout << "large mesh non-manifold fix: " << elapsed.count() << " ms\n";
    EXPECT(elapsed.count() < 20000);

    EXPECT_EQ(fixed.non_manifold_edges_fixed, kFins);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.face_count(), sheet_faces + kFins);
    EXPECT_EQ(mesh.vertex_count(), sheet_vertices + 3 * kFins);
    EXPECT_EQ(mesh.component_count(), 1 + kFins);
}

void test_fix_non_manifold_empty() {
    HalfedgeMesh empty = HalfedgeMesh::from_soup(TriangleSoup{}, false);
    const auto fixed = meshready::fix_non_manifold(empty);
    EXPECT_EQ(fixed.non_manifold_edges_fixed, 0);
    EXPECT_STATS(empty, 0, 0, 0, 0, 0, 0);
}

// Reverse of test_nonmanifold_loops_are_skipped in test_holes.cpp: the same
// setups, but fixing first lets the previously skipped loops be filled.
void test_fix_then_fill() {
    // Vertex-touch case: one extra triangle shares only vertex 4 with the
    // open cube, so there is no non-manifold edge, only a pinched vertex.
    // Filling before fixing skips both loops; after fixing, vertex 4 is
    // split in two, the 4-edge cube hole fills, and the loose triangle stays
    // open as a piece of its own.
    TriangleSoup vertex_touch = make_open_cube();
    vertex_touch.vertices.push_back(Vec3{-1, 0, 1});
    vertex_touch.vertices.push_back(Vec3{-1, -1, 1});
    vertex_touch.faces.push_back({4, 8, 9});
    HalfedgeMesh vertexed = HalfedgeMesh::from_soup(vertex_touch, false);
    const auto skipped = meshready::fill_small_holes(vertexed, 32);
    EXPECT_EQ(skipped.holes_filled, 0);
    HalfedgeMesh fixed_vertexed = HalfedgeMesh::from_soup(vertex_touch, false);
    const auto vertex_fix = meshready::fix_non_manifold(fixed_vertexed);
    EXPECT_EQ(vertex_fix.non_manifold_edges_fixed, 0);
    EXPECT_EQ(fixed_vertexed.vertex_count(), 11);
    EXPECT_EQ(fixed_vertexed.non_manifold_edge_count(), 0);
    const auto filled_vertexed = meshready::fill_small_holes(fixed_vertexed, 32);
    EXPECT_EQ(filled_vertexed.holes_filled, 1);
    EXPECT_EQ(filled_vertexed.faces_added, 2);
    EXPECT_EQ(fixed_vertexed.boundary_loop_count(), 1);
    EXPECT_EQ(fixed_vertexed.non_manifold_edge_count(), 0);

    // Edge-touch case: three extra triangles share edge 4-8 with each
    // other, so that edge is non-manifold and the cube hole is skipped.
    // After fixing, the three fan triangles are isolated open pieces and stay
    // open. The cube hole fills in the first run, and a second adds nothing.
    TriangleSoup edge_touch = make_open_cube();
    edge_touch.vertices.push_back(Vec3{-1, -1, 2});
    edge_touch.vertices.push_back(Vec3{-1, 0, 2});
    edge_touch.vertices.push_back(Vec3{-2, -1, 2});
    edge_touch.vertices.push_back(Vec3{-1, -2, 2});
    edge_touch.faces.push_back({4, 8, 9});
    edge_touch.faces.push_back({4, 8, 10});
    edge_touch.faces.push_back({4, 8, 11});
    HalfedgeMesh edged = HalfedgeMesh::from_soup(edge_touch, false);
    const auto edge_skipped = meshready::fill_small_holes(edged, 32);
    EXPECT_EQ(edge_skipped.holes_filled, 0);
    HalfedgeMesh fixed_edged = HalfedgeMesh::from_soup(edge_touch, false);
    const auto edge_fix = meshready::fix_non_manifold(fixed_edged);
    EXPECT_EQ(edge_fix.non_manifold_edges_fixed, 1);
    EXPECT_STATS(fixed_edged, 17, 13, 26, 4, 4, 0);
    const auto first_fill = meshready::fill_small_holes(fixed_edged, 32);
    EXPECT_EQ(first_fill.holes_filled, 1);
    EXPECT_EQ(first_fill.faces_added, 2);
    EXPECT_EQ(first_fill.outer_boundaries_kept, 3);
    EXPECT_EQ(fixed_edged.boundary_loop_count(), 3);
    const auto second_fill = meshready::fill_small_holes(fixed_edged, 32);
    EXPECT_EQ(second_fill.holes_filled, 0);
    EXPECT_EQ(fixed_edged.boundary_loop_count(), 3);
    EXPECT_EQ(fixed_edged.non_manifold_edge_count(), 0);
}


// Square split along a seam: vertices 4 and 5 duplicate 0 and 2 exactly,
// so the two triangles share no edge and form two components.
TriangleSoup make_seam_square(double seam_offset = 0) {
    TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
        {seam_offset, 0, 0}, {1 + seam_offset, 1, 0},
    };
    soup.faces = {{0, 1, 2}, {4, 5, 3}};
    return soup;
}

void test_duplicate_points_exact() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_seam_square(), false);
    EXPECT_STATS(mesh, 6, 2, 6, 2, 2, 0);
    const auto diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(diagnosis.exact_duplicate_groups, 2);
    EXPECT_EQ(diagnosis.exact_duplicate_vertices, 2);
    EXPECT_EQ(diagnosis.near_duplicate_groups, 0);
    EXPECT_EQ(diagnosis.near_duplicate_vertices, 0);
    // Diagnosis is read-only: the seam survives until welding is asked for.
    EXPECT_STATS(mesh, 6, 2, 6, 2, 2, 0);

    const auto welded = meshready::weld_duplicate_points(mesh, 0);
    EXPECT_EQ(welded.vertices_merged, 2);
    EXPECT_EQ(welded.faces_removed, 0);
    EXPECT(welded.weld_epsilon == 0);
    // One square: the seam edge is now shared, one component, one loop.
    EXPECT_STATS(mesh, 4, 2, 5, 1, 1, 0);
    const auto after = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(after.exact_duplicate_groups, 0);
    EXPECT_EQ(after.exact_duplicate_vertices, 0);
    // A second weld is a no-op.
    const auto again = meshready::weld_duplicate_points(mesh, 0);
    EXPECT_EQ(again.vertices_merged, 0);
    EXPECT_EQ(again.faces_removed, 0);
    EXPECT_STATS(mesh, 4, 2, 5, 1, 1, 0);
}

void test_duplicate_points_near() {
    // Seam vertices offset by half the default epsilon: near, not exact.
    HalfedgeMesh mesh =
        HalfedgeMesh::from_soup(make_seam_square(0.5 * meshready::kDefaultDuplicateEpsilon),
                                false);
    const auto diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(diagnosis.exact_duplicate_groups, 0);
    EXPECT_EQ(diagnosis.exact_duplicate_vertices, 0);
    EXPECT_EQ(diagnosis.near_duplicate_groups, 2);
    EXPECT_EQ(diagnosis.near_duplicate_vertices, 2);
    // An exact weld must not merge them.
    HalfedgeMesh exact_only = mesh;
    const auto exact_weld = meshready::weld_duplicate_points(exact_only, 0);
    EXPECT_EQ(exact_weld.vertices_merged, 0);
    EXPECT_STATS(exact_only, 6, 2, 6, 2, 2, 0);
    // The default epsilon weld does, keeping the lowest-index positions.
    const auto welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.vertices_merged, 2);
    EXPECT_EQ(welded.faces_removed, 0);
    EXPECT_STATS(mesh, 4, 2, 5, 1, 1, 0);
    EXPECT(mesh.to_soup().vertices[0] == Vec3({0, 0, 0}));
    EXPECT(mesh.to_soup().vertices[2] == Vec3({1, 1, 0}));

    // Offset beyond the default epsilon: reported clean, nothing merges,
    // until the caller passes a larger epsilon.
    HalfedgeMesh far = HalfedgeMesh::from_soup(make_seam_square(0.01), false);
    const auto far_diagnosis = meshready::diagnose_duplicate_points(far);
    EXPECT_EQ(far_diagnosis.near_duplicate_groups, 0);
    EXPECT_EQ(far_diagnosis.near_duplicate_vertices, 0);
    EXPECT_EQ(meshready::weld_duplicate_points(far).vertices_merged, 0);
    EXPECT_EQ(meshready::weld_duplicate_points(far, 0.02).vertices_merged, 2);
    EXPECT_STATS(far, 4, 2, 5, 1, 1, 0);
}

void test_duplicate_points_degenerate_face_removed() {
    // Vertex 2 sits within epsilon of vertex 1, so face {0,1,2} collapses
    // to a repeated corner when welded and must be dropped, not written.
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1, 0, 0}, {1, 0.5 * meshready::kDefaultDuplicateEpsilon, 0},
                     {0, 1, 0}};
    soup.faces = {{0, 1, 3}, {0, 1, 2}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    // Both faces use edge 0-1 in the same direction: non-manifold, no loop.
    EXPECT_STATS(mesh, 4, 2, 5, 0, 1, 1);
    const auto welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.vertices_merged, 1);
    EXPECT_EQ(welded.faces_removed, 1);
    EXPECT_STATS(mesh, 3, 1, 3, 1, 1, 0);
    EXPECT_EQ(mesh.skipped_degenerate_face_count(), 1);
}

// Copies of the tetrahedron, each with its own vertices, moved by step * copy.
TriangleSoup make_stacked_tetrahedra(int copies, double step, bool flip_last = false) {
    const TriangleSoup tetra = make_tetrahedron();
    TriangleSoup soup;
    for (int copy = 0; copy < copies; ++copy) {
        const int base = static_cast<int>(soup.vertices.size());
        for (const Vec3& vertex : tetra.vertices) {
            soup.vertices.push_back({vertex.x + step * copy, vertex.y, vertex.z});
        }
        for (const std::array<int, 3>& face : tetra.faces) {
            // Start each copy at another corner: a rotation is the same face.
            std::array<int, 3> corners = {base + face[static_cast<std::size_t>(copy % 3)],
                                          base + face[static_cast<std::size_t>((copy + 1) % 3)],
                                          base + face[static_cast<std::size_t>((copy + 2) % 3)]};
            if (flip_last && copy == copies - 1) {
                std::swap(corners[1], corners[2]);
            }
            soup.faces.push_back(corners);
        }
    }
    return soup;
}

void test_weld_coincident_tetrahedra() {
    // Exact copies, and copies within epsilon of each other.
    for (const double step : {0.0, 0.25 * meshready::kDefaultDuplicateEpsilon}) {
        for (const int copies : {2, 4}) {
            HalfedgeMesh mesh =
                HalfedgeMesh::from_soup(make_stacked_tetrahedra(copies, step), false);
            const auto welded = meshready::weld_duplicate_points(mesh);
            EXPECT_EQ(welded.vertices_merged, 4 * (copies - 1));
            EXPECT_EQ(welded.faces_removed, 0);
            EXPECT_EQ(welded.duplicate_faces_removed, 4 * (copies - 1));
            EXPECT_EQ(welded.opposite_face_pairs_kept, 0);
            EXPECT_STATS(mesh, 4, 4, 6, 0, 1, 0);
            EXPECT(meshready::is_closed_shell(mesh.stats()));
            // Repeated faces are not degenerate ones.
            EXPECT_EQ(mesh.skipped_degenerate_face_count(), 0);
            // The first copy survives, in its original order.
            EXPECT(mesh.to_soup().faces == make_tetrahedron().faces);
            // Nothing is left for the next pass to tear apart.
            const auto fixed = meshready::fix_non_manifold(mesh);
            EXPECT_EQ(fixed.non_manifold_edges_fixed, 0);
            EXPECT_STATS(mesh, 4, 4, 6, 0, 1, 0);
            EXPECT_EQ(meshready::weld_duplicate_points(mesh).duplicate_faces_removed, 0);
        }
    }
}

void test_weld_drops_repeats_already_present() {
    // The points are already joined, as after loading an STL: nothing merges,
    // and the repeated faces still go.
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_stacked_tetrahedra(2, 0), true);
    EXPECT_STATS(mesh, 4, 8, 6, 0, 1, 6);
    const auto welded = meshready::weld_duplicate_points(mesh, 0);
    EXPECT_EQ(welded.vertices_merged, 0);
    EXPECT_EQ(welded.duplicate_faces_removed, 4);
    EXPECT_STATS(mesh, 4, 4, 6, 0, 1, 0);
}

void test_weld_keeps_opposite_faces() {
    // A two-sided triangle keeps both sides.
    TriangleSoup sheet;
    sheet.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    sheet.faces = {{0, 1, 2}, {3, 5, 4}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(sheet, false);
    auto welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.vertices_merged, 3);
    EXPECT_EQ(welded.duplicate_faces_removed, 0);
    EXPECT_EQ(welded.opposite_face_pairs_kept, 1);
    EXPECT_STATS(mesh, 3, 2, 3, 0, 1, 0);

    // Two copies one way and one the other way: one of each facing is left.
    mesh = HalfedgeMesh::from_soup(make_stacked_tetrahedra(3, 0, true), false);
    welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.duplicate_faces_removed, 4);
    EXPECT_EQ(welded.opposite_face_pairs_kept, 4);
    EXPECT_EQ(mesh.face_count(), 8);

    // Two solids that touch along one whole face keep the wall between them.
    TriangleSoup solids = make_tetrahedron();
    solids.vertices.insert(solids.vertices.end(),
                           {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1}});
    solids.faces.insert(solids.faces.end(), {{4, 5, 6}, {4, 7, 5}, {5, 7, 6}, {6, 7, 4}});
    mesh = HalfedgeMesh::from_soup(solids, false);
    welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.vertices_merged, 3);
    EXPECT_EQ(welded.duplicate_faces_removed, 0);
    EXPECT_EQ(welded.opposite_face_pairs_kept, 1);
    EXPECT_EQ(mesh.face_count(), 8);
}

void test_duplicate_points_chaining_and_empty() {
    // Transitive chaining: 0, 0.9e, 1.8e form one cluster at epsilon e
    // even though the ends are 1.8e apart. Unused vertices still count.
    const double e = meshready::kDefaultDuplicateEpsilon;
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {0.9 * e, 0, 0}, {1.8 * e, 0, 0}, {5, 5, 5}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const auto diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(diagnosis.exact_duplicate_vertices, 0);
    EXPECT_EQ(diagnosis.near_duplicate_groups, 1);
    EXPECT_EQ(diagnosis.near_duplicate_vertices, 2);
    const auto welded = meshready::weld_duplicate_points(mesh);
    EXPECT_EQ(welded.vertices_merged, 2);
    EXPECT_EQ(mesh.vertex_count(), 2);

    HalfedgeMesh empty = HalfedgeMesh::from_soup(TriangleSoup{}, false);
    const auto empty_diagnosis = meshready::diagnose_duplicate_points(empty);
    EXPECT_EQ(empty_diagnosis.exact_duplicate_groups, 0);
    EXPECT_EQ(empty_diagnosis.near_duplicate_groups, 0);
    EXPECT_EQ(meshready::weld_duplicate_points(empty).vertices_merged, 0);

    // Negative and non-finite epsilons are rejected, not treated as 0.
    bool threw = false;
    try {
        (void)meshready::diagnose_duplicate_points(mesh, -1);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    EXPECT(threw);
    threw = false;
    try {
        (void)meshready::weld_duplicate_points(
            mesh, std::numeric_limits<double>::quiet_NaN());
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    EXPECT(threw);
}

void test_duplicate_points_report_json() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_seam_square(), false);
    meshready::StatsReport stats;
    stats.input_path = "seam.ply";
    stats.output_path = "seam_out.ply";
    stats.input_format = "ply_ascii";
    stats.output_format = "ply_binary_little_endian";
    stats.diagnosis = meshready::diagnose_duplicate_points(mesh);
    stats.weld_duplicate_points_applied = true;
    stats.weld_duplicate_points = meshready::weld_duplicate_points(mesh, 0);
    stats.stats = mesh.stats();
    stats.has_checklist = true;
    stats.input_stats = HalfedgeMesh::from_soup(make_seam_square(), false).stats();
    stats.diagnosis_after = meshready::diagnose_duplicate_points(mesh);
    const std::string text = meshready::stats_report_json(stats);
    EXPECT(text.find("\"diagnosis\": {") != std::string::npos);
    EXPECT(text.find("\"exact_duplicate_groups\": 2") != std::string::npos);
    EXPECT(text.find("\"exact_duplicate_vertices\": 2") != std::string::npos);
    EXPECT(text.find("\"near_duplicate_groups\": 0") != std::string::npos);
    EXPECT(text.find("\"epsilon\": 1e-04") != std::string::npos);
    EXPECT(text.find("\"weld_duplicate_points\": {") != std::string::npos);
    EXPECT(text.find("\"vertices_merged\": 2") != std::string::npos);
    EXPECT(text.find("\"duplicate_faces_removed\": 0") != std::string::npos);
    EXPECT(text.find("\"opposite_face_pairs_kept\": 0") != std::string::npos);
    // Existing fields keep their names and places.
    EXPECT(text.find("\"vertices\": 4") != std::string::npos);
    EXPECT(text.find("\"remove_small_components\": \"off\"") != std::string::npos);
    // Before/after checklist: the seam square goes 6 vertices / 2
    // components / 2 exact duplicates to 4 / 1 / 0 after welding, and an
    // open square is not a closed shell on either side.
    EXPECT(text.find("\"checklist\": {") != std::string::npos);
    EXPECT(text.find("\"before\": {") != std::string::npos);
    EXPECT(text.find("\"after\": {") != std::string::npos);
    EXPECT(text.find("\"boundary_edges\": 6") != std::string::npos);
    EXPECT(text.find("\"boundary_edges\": 4") != std::string::npos);
    EXPECT(text.find("\"closed_shell\": false") != std::string::npos);
    EXPECT(text.find("\"exact_duplicate_vertices\": 0") != std::string::npos);

    meshready::StatsReport off;
    const std::string off_text = meshready::stats_report_json(off);
    EXPECT(off_text.find("\"weld_duplicate_points\": \"off\"") != std::string::npos);
    EXPECT(off_text.find("\"diagnosis\": {") != std::string::npos);
}

}  // namespace

int main() {
    test_empty_and_triangle();
    test_closed_shapes();
    test_boundaries();
    test_components();
    test_nonmanifold();
    test_nonmanifold_edge_segments_and_closed_shell();
    test_weld();
    test_degenerate_and_errors();
    test_fixtures();
    test_remove_small_components_two_triangles();
    test_remove_small_components_keeps_large();
    test_remove_small_components_vertex_touching();
    test_remove_small_components_empty();
    test_remove_then_fill();
    test_fix_non_manifold_fan();
    test_fix_non_manifold_same_direction();
    test_fix_non_manifold_manifold_unchanged();
    test_fix_non_manifold_large_mesh();
    test_fix_non_manifold_empty();
    test_fix_then_fill();
    test_duplicate_points_exact();
    test_duplicate_points_near();
    test_duplicate_points_degenerate_face_removed();
    test_weld_coincident_tetrahedra();
    test_weld_drops_repeats_already_present();
    test_weld_keeps_opposite_faces();
    test_duplicate_points_chaining_and_empty();
    test_duplicate_points_report_json();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
