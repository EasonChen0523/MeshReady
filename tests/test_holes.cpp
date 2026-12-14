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
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using meshready::HalfedgeMesh;
using meshready::RepairReport;
using meshready::TriangleSoup;
using meshready::Vec3;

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
        for (const HalfedgeMesh::BoundaryLoop& loop : mesh.boundary_loops()) {
            std::cerr << "  edges " << loop.vertices.size() << " perimeter " << loop.perimeter
                      << " nonmanifold_edge " << loop.nonmanifold_edge << " nonmanifold_vertex "
                      << loop.nonmanifold_vertex << "\n";
        }
        ++g_failures;
    }
}

Vec3 face_normal(const TriangleSoup& soup, std::size_t face) {
    const std::array<int, 3>& corners = soup.faces[face];
    const Vec3& a = soup.vertices[static_cast<std::size_t>(corners[0])];
    const Vec3& b = soup.vertices[static_cast<std::size_t>(corners[1])];
    const Vec3& c = soup.vertices[static_cast<std::size_t>(corners[2])];
    const double ux = b.x - a.x;
    const double uy = b.y - a.y;
    const double uz = b.z - a.z;
    const double vx = c.x - a.x;
    const double vy = c.y - a.y;
    const double vz = c.z - a.z;
    return Vec3{uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
}


void expect_consistent_orientation(const TriangleSoup& soup) {
    struct Directed {
        int from = 0;
        int to = 0;
    };
    std::vector<std::pair<std::uint64_t, Directed>> records;
    records.reserve(soup.faces.size() * 3);
    for (const std::array<int, 3>& face : soup.faces) {
        for (int corner = 0; corner < 3; ++corner) {
            const int from = face[static_cast<std::size_t>(corner)];
            const int to = face[static_cast<std::size_t>((corner + 1) % 3)];
            const int lo = std::min(from, to);
            const int hi = std::max(from, to);
            const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(lo)) << 32) |
                                      static_cast<std::uint32_t>(hi);
            records.push_back({key, Directed{from, to}});
        }
    }
    std::sort(records.begin(), records.end(),
              [](const std::pair<std::uint64_t, Directed>& left,
                 const std::pair<std::uint64_t, Directed>& right) { return left.first < right.first; });
    for (std::size_t index = 0; index < records.size();) {
        std::size_t end = index + 1;
        while (end < records.size() && records[end].first == records[index].first) {
            ++end;
        }
        const std::size_t count = end - index;
        if (count > 2) {
            std::cerr << "edge used by more than two faces\n";
            ++g_failures;
        } else if (count == 2) {
            const Directed& first = records[index].second;
            const Directed& second = records[index + 1].second;
            const bool opposite = first.from == second.to && first.to == second.from;
            if (!opposite) {
                std::cerr << "adjacent faces use an edge in the same direction\n";
                ++g_failures;
            }
        }
        index = end;
    }
}

void expect_idempotent(HalfedgeMesh& mesh, int max_boundary_edges) {
    const TriangleSoup before = mesh.to_soup();
    const auto stats = mesh.stats();
    const int skipped = mesh.skipped_degenerate_face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, max_boundary_edges);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(mesh.stats() == stats);
    EXPECT_EQ(mesh.skipped_degenerate_face_count(), skipped);
    const TriangleSoup after = mesh.to_soup();
    EXPECT(after.vertices == before.vertices);
    EXPECT(after.faces == before.faces);
}

struct CellSkip {
    int i = 0;
    int j = 0;
    int which = 0;  // 0 = first triangle, 1 = second, 2 = both
};

TriangleSoup make_grid(int cells_x, int cells_y, const std::vector<CellSkip>& skips) {
    TriangleSoup soup;
    for (int j = 0; j <= cells_y; ++j) {
        for (int i = 0; i <= cells_x; ++i) {
            soup.vertices.push_back(Vec3{static_cast<double>(i), static_cast<double>(j), 0});
        }
    }
    const auto index_of = [cells_x](int i, int j) { return j * (cells_x + 1) + i; };
    const auto skipped = [&](int i, int j, int which) {
        for (const CellSkip& skip : skips) {
            if (skip.i == i && skip.j == j && (skip.which == which || skip.which == 2)) {
                return true;
            }
        }
        return false;
    };
    for (int j = 0; j < cells_y; ++j) {
        for (int i = 0; i < cells_x; ++i) {
            const int v00 = index_of(i, j);
            const int v10 = index_of(i + 1, j);
            const int v01 = index_of(i, j + 1);
            const int v11 = index_of(i + 1, j + 1);
            if (!skipped(i, j, 0)) {
                soup.faces.push_back({v00, v10, v11});
            }
            if (!skipped(i, j, 1)) {
                soup.faces.push_back({v00, v11, v01});
            }
        }
    }
    return soup;
}

bool reason_is(const RepairReport& report, int edge_count, const char* reason) {
    for (const meshready::SkippedBoundary& skipped : report.skipped) {
        if (skipped.edge_count == edge_count && skipped.reason == reason) {
            return true;
        }
    }
    return false;
}

void test_open_cube_hole_closes() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_open_cube(), false);
    expect_loops(mesh, {4});
    const TriangleSoup before = mesh.to_soup();
    const RepairReport report = meshready::fill_small_holes(mesh, 4);
    EXPECT_EQ(report.boundary_loops_found, 1);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.holes_skipped, 0);
    EXPECT_EQ(report.faces_added, 2);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(!report.largest_boundary_preserved);
    EXPECT_EQ(mesh.boundary_loop_count(), 0);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.face_count(), 12);
    EXPECT_EQ(mesh.vertex_count(), 8);
    EXPECT_EQ(mesh.edge_count(), 18);
    EXPECT_EQ(mesh.component_count(), 1);
    EXPECT_EQ(mesh.vertex_count() - mesh.edge_count() + mesh.face_count(), 2);

    const TriangleSoup after = mesh.to_soup();
    EXPECT(after.vertices == before.vertices);
    EXPECT_EQ(after.faces.size(), before.faces.size() + 2);
    for (std::size_t face = 0; face < before.faces.size(); ++face) {
        EXPECT(after.faces[face] == before.faces[face]);
    }
    int caps = 0;
    for (std::size_t face = before.faces.size(); face < after.faces.size(); ++face) {
        const Vec3 normal = face_normal(after, face);
        EXPECT(normal.z > 0.5);
        ++caps;
    }
    EXPECT_EQ(caps, 2);
    expect_consistent_orientation(after);
    expect_idempotent(mesh, 4);
    expect_idempotent(mesh, 1000);
}

void test_threshold_keeps_a_larger_hole() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_open_cube(), false);
    const TriangleSoup before = mesh.to_soup();
    const RepairReport report = meshready::fill_small_holes(mesh, 3);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(report.largest_boundary_preserved);
    EXPECT(reason_is(report, 4, "exceeds max_boundary_edges"));
    expect_loops(mesh, {4});
    EXPECT(mesh.to_soup().faces == before.faces);
    expect_idempotent(mesh, 3);
}

void test_grid_keeps_the_outer_boundary() {
    const TriangleSoup soup = make_grid(5, 5, {{1, 1, 0}, {3, 3, 0}});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {3, 3, 20});
    const int faces_before = mesh.face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(report.boundary_loops_found, 3);
    EXPECT_EQ(report.holes_filled, 2);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT_EQ(report.faces_added, 2);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(report.largest_boundary_preserved);
    EXPECT(reason_is(report, 20, "largest boundary preserved"));
    EXPECT_EQ(report.holes_filled + report.holes_skipped, report.boundary_loops_found);
    expect_loops(mesh, {20});
    EXPECT_EQ(mesh.face_count(), faces_before + 2);
    EXPECT_EQ(mesh.vertex_count(), 36);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);
    const TriangleSoup after = mesh.to_soup();
    expect_consistent_orientation(after);
    for (std::size_t face = static_cast<std::size_t>(faces_before); face < after.faces.size(); ++face) {
        EXPECT(face_normal(after, face).z > 0.5);
    }
    expect_idempotent(mesh, 8);

    HalfedgeMesh again = HalfedgeMesh::from_soup(soup, false);
    const RepairReport wide = meshready::fill_small_holes(again, 1000);
    EXPECT_EQ(wide.holes_filled, 2);
    EXPECT(wide.largest_boundary_preserved);
    expect_loops(again, {20});
    EXPECT_EQ(again.non_manifold_edge_count(), 0);
}

void test_oversized_interior_hole_stays_open() {
    std::vector<CellSkip> skips = {{1, 1, 2}, {2, 1, 2}, {1, 2, 2}, {2, 2, 2}, {4, 4, 0}};
    const TriangleSoup soup = make_grid(6, 6, skips);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {3, 8, 24});
    const RepairReport report = meshready::fill_small_holes(mesh, 4);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 1);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT_EQ(report.holes_skipped, 2);
    EXPECT(report.largest_boundary_preserved);
    EXPECT(reason_is(report, 24, "largest boundary preserved"));
    EXPECT(reason_is(report, 8, "exceeds max_boundary_edges"));
    expect_loops(mesh, {8, 24});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    expect_consistent_orientation(mesh.to_soup());
    expect_idempotent(mesh, 4);
}

void test_single_triangle_is_not_capped() {
    // Capping a lone triangle's 3-edge loop gives a back-to-back pair: a
    // zero-volume "closed shell" lying on the original face. The cap would
    // fold 180 degrees against its neighbor, so the loop is skipped as the
    // outer boundary of an open surface.
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_single_triangle(), false);
    const TriangleSoup before = mesh.to_soup();
    const RepairReport report = meshready::fill_small_holes(mesh, 3);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 3, "boundary is the outer boundary of an open surface"));
    EXPECT(report.largest_boundary_preserved);
    EXPECT(mesh.to_soup().faces == before.faces);
    expect_loops(mesh, {3});
    expect_idempotent(mesh, 3);
}

void test_flat_disk_outer_boundary_is_not_capped() {
    // Problem #5 from review: a flat hexagonal fan around a center vertex is
    // an open disk with one 6-edge boundary. Its fan diagonals are not mesh
    // edges, so the lone-loop edge check does not catch it, and it used to
    // be filled into a zero-volume shell reported as closed. The patch would
    // fold back over the disk, so it is skipped as an outer boundary now.
    TriangleSoup soup;
    soup.vertices.push_back(Vec3{0, 0, 0});
    for (int k = 0; k < 6; ++k) {
        const double angle = k * 3.14159265358979323846 / 3;
        soup.vertices.push_back(Vec3{std::cos(angle), std::sin(angle), 0});
    }
    for (int k = 0; k < 6; ++k) {
        soup.faces.push_back({0, 1 + k, 1 + (k + 1) % 6});
    }
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {6});
    const RepairReport report = meshready::fill_small_holes(mesh, 32);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT(reason_is(report, 6, "boundary is the outer boundary of an open surface"));
    EXPECT_EQ(mesh.face_count(), 6);
    EXPECT(!meshready::is_closed_shell(mesh.stats()));

    // A gently curved cap (a shallow dome) folds back too.
    for (int k = 1; k <= 6; ++k) {
        soup.vertices[static_cast<std::size_t>(k)].z = -0.2;
    }
    HalfedgeMesh dome = HalfedgeMesh::from_soup(soup, false);
    const RepairReport dome_report = meshready::fill_small_holes(dome, 32);
    EXPECT_EQ(dome_report.holes_filled, 0);
    EXPECT(reason_is(dome_report, 6, "boundary is the outer boundary of an open surface"));
}

void test_nonmanifold_loops_are_skipped() {
    TriangleSoup edge_touch = make_open_cube();
    edge_touch.vertices.push_back(Vec3{-1, -1, 2});
    edge_touch.vertices.push_back(Vec3{-1, 0, 2});
    edge_touch.vertices.push_back(Vec3{-2, -1, 2});
    edge_touch.vertices.push_back(Vec3{-1, -2, 2});
    edge_touch.faces.push_back({4, 8, 9});
    edge_touch.faces.push_back({4, 8, 10});
    edge_touch.faces.push_back({4, 8, 11});
    HalfedgeMesh edged = HalfedgeMesh::from_soup(edge_touch, false);
    const int edged_faces = edged.face_count();
    const RepairReport edge_report = meshready::fill_small_holes(edged, 32);
    EXPECT_EQ(edge_report.holes_filled, 0);
    EXPECT_EQ(edge_report.faces_added, 0);
    EXPECT(edge_report.holes_skipped >= 1);
    EXPECT(reason_is(edge_report, 4, "touches non-manifold edge"));
    EXPECT_EQ(edged.face_count(), edged_faces);
    EXPECT(edged.to_soup().faces == edge_touch.faces);

    TriangleSoup vertex_touch = make_open_cube();
    vertex_touch.vertices.push_back(Vec3{-1, 0, 1});
    vertex_touch.vertices.push_back(Vec3{-1, -1, 1});
    vertex_touch.faces.push_back({4, 8, 9});
    HalfedgeMesh vertexed = HalfedgeMesh::from_soup(vertex_touch, false);
    expect_loops(vertexed, {3, 4});
    const RepairReport vertex_report = meshready::fill_small_holes(vertexed, 32);
    EXPECT_EQ(vertex_report.boundary_loops_found, 2);
    EXPECT_EQ(vertex_report.holes_filled, 0);
    EXPECT_EQ(vertex_report.faces_added, 0);
    EXPECT_EQ(vertex_report.holes_skipped, 2);
    EXPECT(reason_is(vertex_report, 4, "touches non-manifold vertex"));
    EXPECT(reason_is(vertex_report, 3, "touches non-manifold vertex"));
    EXPECT(vertex_report.largest_boundary_preserved);
    EXPECT(vertexed.to_soup().faces == vertex_touch.faces);
}

void test_perimeter_tie_break() {
    // Two 3-edge loops: a lone triangle (perimeter about 6.8) and the open
    // base of a tetrahedron (perimeter about 3.4). The longer perimeter wins
    // the tie on edge count, so the triangle's loop is preserved and the
    // tetrahedron's base is capped. The small part is an open tetrahedron,
    // not a second lone triangle, because capping a lone triangle would fold
    // back onto it and is skipped.
    TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {5, 0, 0}, {6, 0, 0}, {5, 1, 0}, {5.3, 0.3, 1},
    };
    soup.faces = {{0, 1, 2}, {3, 4, 6}, {4, 5, 6}, {5, 3, 6}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {3, 3});
    const RepairReport report = meshready::fill_small_holes(mesh, 10);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 1);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(report.largest_boundary_preserved);
    EXPECT(reason_is(report, 3, "largest boundary preserved"));
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    expect_consistent_orientation(mesh.to_soup());

    int large_faces = 0;
    int small_faces = 0;
    for (const std::array<int, 3>& face : mesh.to_soup().faces) {
        const bool large = face[0] <= 2 && face[1] <= 2 && face[2] <= 2;
        const bool small = face[0] >= 3 && face[1] >= 3 && face[2] >= 3;
        large_faces += large ? 1 : 0;
        small_faces += small ? 1 : 0;
    }
    EXPECT_EQ(large_faces, 1);
    EXPECT_EQ(small_faces, 4);
}

void test_collinear_hole_is_skipped() {
    // Three distinct collinear vertices have no area, so the dynamic program
    // rejects every triangle and the fan must not insert a zero-area face.
    TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    soup.faces = {{0, 1, 2}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 3, "cannot triangulate boundary"));
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.face_count(), 1);
    expect_consistent_orientation(mesh.to_soup());
    expect_idempotent(mesh, 8);
}

void test_single_outer_boundary_is_not_filled() {
    // A triangulated grid patch has exactly one boundary loop, and it is the
    // outer boundary, not a hole. Filling it must change nothing and must
    // say so, instead of reporting a degenerate boundary.
    const TriangleSoup soup = make_grid(5, 5, {});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {20});
    const int faces_before = mesh.face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, 32);
    EXPECT_EQ(report.boundary_loops_found, 1);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 20, "boundary is the outer boundary of an open surface"));
    EXPECT_EQ(mesh.face_count(), faces_before);
    EXPECT(mesh.to_soup().faces == soup.faces);
    expect_loops(mesh, {20});
    expect_idempotent(mesh, 32);
}

void test_loop_too_long_to_triangulate_is_skipped() {
    // A 600-edge outer loop is longer than the 512-edge triangulation cap,
    // so it is skipped before the cubic dynamic program runs, even though
    // the requested threshold is larger.
    const TriangleSoup soup = make_grid(150, 150, {});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {600});
    const int faces_before = mesh.face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, 1000);
    EXPECT_EQ(report.boundary_loops_found, 1);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 600, "boundary too long to triangulate"));
    EXPECT_EQ(mesh.face_count(), faces_before);
    EXPECT(mesh.to_soup().faces == soup.faces);
    expect_loops(mesh, {600});
}

void test_closed_mesh_and_degenerate_count() {
    HalfedgeMesh closed = HalfedgeMesh::from_soup(make_tetrahedron(), false);
    const RepairReport report = meshready::fill_small_holes(closed, 32);
    EXPECT_EQ(report.boundary_loops_found, 0);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(!report.largest_boundary_preserved);
    EXPECT_EQ(closed.face_count(), 4);
    expect_idempotent(closed, 32);

    TriangleSoup soup = make_open_cube();
    soup.faces.push_back({0, 0, 1});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_EQ(mesh.skipped_degenerate_face_count(), 1);
    const RepairReport filled = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(filled.holes_filled, 1);
    EXPECT_EQ(mesh.boundary_loop_count(), 0);
    EXPECT_EQ(mesh.skipped_degenerate_face_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
}

void test_filled_faces_round_trip_as_added() {
    const TriangleSoup soup = make_grid(5, 5, {{1, 1, 0}, {3, 3, 0}});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const int faces_before = mesh.face_count();
    const TriangleSoup before = mesh.to_soup();
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(report.faces_added, 2);
    TriangleSoup after = mesh.to_soup();
    EXPECT_EQ(after.faces.size(), before.faces.size() + static_cast<std::size_t>(report.faces_added));
    for (std::size_t face = 0; face < before.faces.size(); ++face) {
        EXPECT(after.faces[face] == before.faces[face]);
    }
    after.face_added.assign(after.faces.size(), 0);
    for (std::size_t face = static_cast<std::size_t>(faces_before); face < after.faces.size(); ++face) {
        after.face_added[face] = 1;
    }

    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "meshready-added-roundtrip";
    std::filesystem::create_directories(directory);
    const meshready::MeshFormat formats[] = {meshready::MeshFormat::PlyAscii,
                                             meshready::MeshFormat::PlyBinaryLittleEndian};
    const char* names[] = {"filled_ascii.ply", "filled_binary.ply"};
    for (int index = 0; index < 2; ++index) {
        const std::filesystem::path path = directory / names[index];
        meshready::write_mesh(path.string(), after, formats[index]);
        const meshready::ImportedSoup imported = meshready::read_mesh(path.string());
        EXPECT(imported.format == formats[index]);
        EXPECT_EQ(imported.soup.face_added.size(), after.face_added.size());
        int marked = 0;
        for (std::size_t face = 0; face < imported.soup.face_added.size(); ++face) {
            EXPECT_EQ(static_cast<int>(imported.soup.face_added[face]),
                      static_cast<int>(after.face_added[face]));
            if (imported.soup.face_added[face] != 0) {
                ++marked;
            }
        }
        EXPECT_EQ(marked, report.faces_added);
        EXPECT(imported.soup.faces == after.faces);
        if (index == 0) {
            std::ifstream file(path);
            std::stringstream buffer;
            buffer << file.rdbuf();
            const std::string text = buffer.str();
            EXPECT(text.find("property uchar added") != std::string::npos);
        }
    }

    TriangleSoup unmarked = after;
    unmarked.face_added.clear();
    const std::filesystem::path plain = directory / "filled_plain.ply";
    meshready::write_mesh(plain.string(), unmarked, meshready::MeshFormat::PlyAscii);
    const meshready::ImportedSoup plain_read = meshready::read_mesh(plain.string());
    EXPECT(plain_read.soup.face_added.empty());
    EXPECT(plain_read.soup.faces == after.faces);
    std::ifstream plain_file(plain);
    std::stringstream plain_buffer;
    plain_buffer << plain_file.rdbuf();
    EXPECT(plain_buffer.str().find("added") == std::string::npos);
}

void test_report_json() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_open_cube(), false);
    meshready::StatsReport stats;
    stats.input_path = "in.stl";
    stats.output_path = "out.stl";
    stats.input_format = "stl_ascii";
    stats.output_format = "stl_binary";
    stats.fill_holes_applied = true;
    stats.fill_holes = meshready::fill_small_holes(mesh, 32);
    stats.stats = mesh.stats();
    stats.degenerate_faces_skipped = mesh.skipped_degenerate_face_count();

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "meshready-hole-report.json";
    meshready::write_stats_report(path.string(), stats);
    std::ifstream input(path);
    std::stringstream buffer;
    buffer << input.rdbuf();
    const std::string text = buffer.str();
    EXPECT(text.find("\"status\": \"applied\"") != std::string::npos);
    EXPECT(text.find("\"max_boundary_edges\": 32") != std::string::npos);
    EXPECT(text.find("\"boundary_loops_found\": 1") != std::string::npos);
    EXPECT(text.find("\"holes_filled\": 1") != std::string::npos);
    EXPECT(text.find("\"holes_skipped\": 0") != std::string::npos);
    EXPECT(text.find("\"faces_added\": 2") != std::string::npos);
    EXPECT(text.find("\"vertices_added\": 0") != std::string::npos);
    EXPECT(text.find("\"largest_boundary_preserved\": false") != std::string::npos);
    EXPECT(text.find("\"skipped\": []") != std::string::npos);
    EXPECT(text.find("\"boundary_loops\": 0") != std::string::npos);
    EXPECT(text.find("\"remove_small_components\": \"off\"") != std::string::npos);
    EXPECT(text.find("\"fix_non_manifold\": \"off\"") != std::string::npos);
}

void test_large_mesh_hole_filling() {
    // Performance regression test (P1-3): a 320x320 grid is 204,800 faces
    // with 36 interior quad holes. Filling them calls add_triangle() 72
    // times on a mesh with ~300k edges, so a per-triangle linear edge scan
    // plus a full validate() per triangle dominates the run. The time is
    // reported, not asserted with a hard limit, so the test does not flake
    // on slow machines; correctness is asserted instead, including the
    // Euler characteristic of a disk (V - E + F == 1), which only holds
    // when every added triangle pairs its twins correctly.
    std::vector<CellSkip> skips;
    for (int j = 10; j < 320; j += 60) {
        for (int i = 10; i < 320; i += 60) {
            skips.push_back({i, j, 2});
        }
    }
    EXPECT_EQ(skips.size(), std::size_t{36});
    const TriangleSoup soup = make_grid(320, 320, skips);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_EQ(mesh.face_count(), 204800 - 72);
    EXPECT_EQ(mesh.boundary_loop_count(), 37);

    const auto start = std::chrono::steady_clock::now();
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    std::cout << "large mesh fill: " << elapsed.count() << " ms for " << report.holes_filled
              << " holes\n";
    EXPECT_EQ(report.holes_filled, 36);
    EXPECT_EQ(report.faces_added, 72);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT_EQ(mesh.face_count(), 204800);
    EXPECT_EQ(mesh.vertex_count(), 321 * 321);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    expect_loops(mesh, {1280});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);
    EXPECT_EQ(mesh.vertex_count() - mesh.edge_count() + mesh.face_count(), 1);
    expect_consistent_orientation(mesh.to_soup());
}

// Grid of cells x cells unit quads with both triangles of every quad at
// i % period == period / 2 and j % period == period / 2 removed, so each
// removed quad is a 4-edge hole. Built directly instead of with make_grid(),
// whose skip lookup is linear in the number of skips per cell.
TriangleSoup make_grid_with_quad_holes(int cells, int period) {
    TriangleSoup soup;
    for (int j = 0; j <= cells; ++j) {
        for (int i = 0; i <= cells; ++i) {
            soup.vertices.push_back(Vec3{static_cast<double>(i), static_cast<double>(j), 0});
        }
    }
    const auto index_of = [cells](int i, int j) { return j * (cells + 1) + i; };
    for (int j = 0; j < cells; ++j) {
        for (int i = 0; i < cells; ++i) {
            if (i % period == period / 2 && j % period == period / 2) {
                continue;
            }
            const int v00 = index_of(i, j);
            const int v10 = index_of(i + 1, j);
            const int v01 = index_of(i, j + 1);
            const int v11 = index_of(i + 1, j + 1);
            soup.faces.push_back({v00, v10, v11});
            soup.faces.push_back({v00, v11, v01});
        }
    }
    return soup;
}

void test_add_triangles_rolls_back() {
    // A batch whose second triangle is rejected must leave the mesh exactly
    // as it was: same soup, same stats, valid invariants, and the hole still
    // fillable afterwards.
    const TriangleSoup soup = make_grid(3, 3, {{1, 1, 2}});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const TriangleSoup before = mesh.to_soup();
    const meshready::MeshStats stats_before = mesh.stats();

    std::vector<HalfedgeMesh::BoundaryLoop> loops = mesh.boundary_loops();
    const HalfedgeMesh::BoundaryLoop* hole = nullptr;
    for (const HalfedgeMesh::BoundaryLoop& loop : loops) {
        if (loop.vertices.size() == 4) {
            hole = &loop;
        }
    }
    EXPECT(hole != nullptr);
    if (hole == nullptr) {
        return;
    }
    // The boundary walk keeps the existing faces on its left, so a cap
    // triangle runs the walk backwards.
    const std::array<int, 3> cap = {hole->vertices[2], hole->vertices[1], hole->vertices[0]};
    // The repeated cap reuses an edge the first copy already made manifold.
    EXPECT(!mesh.add_triangles({cap, cap}));
    mesh.validate_invariants();
    const TriangleSoup after = mesh.to_soup();
    EXPECT_EQ(after.faces.size(), before.faces.size());
    EXPECT(after.faces == before.faces);
    EXPECT(mesh.stats() == stats_before);
    expect_loops(mesh, {4, 12});

    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(mesh.face_count(), 18);
    expect_loops(mesh, {12});
}

void test_many_holes_fill_scales() {
    // Performance regression test: 10,000 small holes in a 400x400 grid
    // (160k vertices). Filling used to copy the whole mesh before every
    // patch, and the boundary walk allocated a vertex-sized array per loop,
    // which made this O(holes * mesh size) and took about 18 s. It is now
    // linear. The time is printed rather than asserted; ctest's TIMEOUT on
    // this test binary catches a regression back to quadratic.
    const TriangleSoup soup = make_grid_with_quad_holes(400, 4);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const int faces_before = mesh.face_count();
    const auto start = std::chrono::steady_clock::now();
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    std::cout << "many holes fill: " << elapsed.count() << " ms for " << report.holes_filled
              << " holes\n";
    EXPECT_EQ(report.boundary_loops_found, 10001);
    EXPECT_EQ(report.holes_filled, 10000);
    EXPECT_EQ(mesh.face_count(), faces_before + 20000);
    EXPECT_EQ(mesh.face_count(), 400 * 400 * 2);
    expect_loops(mesh, {1600});
    EXPECT_EQ(mesh.vertex_count() - mesh.edge_count() + mesh.face_count(), 1);
}

void test_fix_non_manifold_scales() {
    // Performance regression test: a 300x300 grid (90k vertices) with one
    // fin triangle on an interior diagonal. Splitting used to scan every
    // edge of the mesh for every vertex, O(vertices * edges), which took
    // minutes at this size. It is now linear.
    TriangleSoup soup = make_grid(300, 300, {});
    const int apex = static_cast<int>(soup.vertices.size());
    soup.vertices.push_back(Vec3{0.5, 0.5, 1});
    // (0,0)-(1,1) is the diagonal of the first cell, already shared by two
    // grid triangles; the fin makes it a three-face non-manifold edge.
    soup.faces.push_back({0, 301 + 1, apex});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 1);
    const int faces_before = mesh.face_count();
    const auto start = std::chrono::steady_clock::now();
    const RepairReport report = meshready::fix_non_manifold(mesh);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    std::cout << "fix non-manifold: " << elapsed.count() << " ms\n";
    EXPECT_EQ(report.non_manifold_edges_fixed, 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.face_count(), faces_before);
    mesh.validate_invariants();
}

void test_report_json_with_removal() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_two_triangles(), false);
    meshready::StatsReport stats;
    stats.input_path = "in.ply";
    stats.output_path = "out.ply";
    stats.input_format = "ply_ascii";
    stats.output_format = "ply_binary_little_endian";
    stats.remove_small_components_applied = true;
    stats.remove_small_components = meshready::remove_small_components(mesh, 2, false);
    EXPECT_EQ(stats.remove_small_components.components_removed, 2);
    EXPECT_EQ(stats.remove_small_components.faces_removed, 2);
    EXPECT_EQ(mesh.face_count(), 0);
    stats.stats = mesh.stats();
    stats.degenerate_faces_skipped = mesh.skipped_degenerate_face_count();

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "meshready-removal-report.json";
    meshready::write_stats_report(path.string(), stats);
    std::ifstream input(path);
    std::stringstream buffer;
    buffer << input.rdbuf();
    const std::string text = buffer.str();
    EXPECT(text.find("\"fill_small_holes\": \"off\"") != std::string::npos);
    EXPECT(text.find("\"remove_small_components\": {") != std::string::npos);
    EXPECT(text.find("\"status\": \"applied\"") != std::string::npos);
    EXPECT(text.find("\"components_removed\": 2") != std::string::npos);
    EXPECT(text.find("\"faces_removed\": 2") != std::string::npos);
    EXPECT(text.find("\"fix_non_manifold\": \"off\"") != std::string::npos);
    EXPECT(text.find("\"faces\": 0") != std::string::npos);
    EXPECT(text.find("stub") == std::string::npos);
}


// P1-9: a boundary loop well over 100 edges. A flat annulus (ring) with
// 200 segments has a 200-edge inner loop and a 200-edge outer loop; the
// outer loop has the longer perimeter, so it is the largest and stays,
// and the 200-edge inner hole is filled with 198 triangles. The elapsed
// time is printed and only sanity-checked against a very generous bound:
// this guards against an accidental complexity blow-up, not against
// ordinary machine-speed differences.
void test_large_boundary_loop_fills() {
    constexpr int kSegments = 200;
    constexpr double kPi = 3.14159265358979323846;
    TriangleSoup soup;
    for (int index = 0; index < kSegments; ++index) {
        const double angle = 2.0 * kPi * static_cast<double>(index) / kSegments;
        soup.vertices.push_back(Vec3{std::cos(angle), std::sin(angle), 0});
    }
    for (int index = 0; index < kSegments; ++index) {
        const double angle = 2.0 * kPi * static_cast<double>(index) / kSegments;
        soup.vertices.push_back(Vec3{2.0 * std::cos(angle), 2.0 * std::sin(angle), 0});
    }
    for (int index = 0; index < kSegments; ++index) {
        const int next = (index + 1) % kSegments;
        const int inner = index;
        const int inner_next = next;
        const int outer = kSegments + index;
        const int outer_next = kSegments + next;
        soup.faces.push_back({inner, outer, outer_next});
        soup.faces.push_back({inner, outer_next, inner_next});
    }

    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    EXPECT_EQ(mesh.face_count(), 2 * kSegments);
    expect_loops(mesh, {kSegments, kSegments});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);

    const auto start = std::chrono::steady_clock::now();
    const RepairReport report = meshready::fill_small_holes(mesh, kSegments);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    std::cout << "large boundary fill: " << elapsed.count() << " ms for a " << kSegments
              << "-edge hole\n";
    EXPECT(elapsed.count() < 120000);

    EXPECT_EQ(report.boundary_loops_found, 2);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT_EQ(report.faces_added, kSegments - 2);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(report.largest_boundary_preserved);
    EXPECT_EQ(mesh.face_count(), 2 * kSegments + (kSegments - 2));
    expect_loops(mesh, {kSegments});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);
    expect_consistent_orientation(mesh.to_soup());
}

}  // namespace

int main() {
    test_open_cube_hole_closes();
    test_threshold_keeps_a_larger_hole();
    test_grid_keeps_the_outer_boundary();
    test_oversized_interior_hole_stays_open();
    test_single_triangle_is_not_capped();
    test_flat_disk_outer_boundary_is_not_capped();
    test_nonmanifold_loops_are_skipped();
    test_perimeter_tie_break();
    test_collinear_hole_is_skipped();
    test_single_outer_boundary_is_not_filled();
    test_loop_too_long_to_triangulate_is_skipped();
    test_closed_mesh_and_degenerate_count();
    test_filled_faces_round_trip_as_added();
    test_large_mesh_hole_filling();
    test_report_json();
    test_report_json_with_removal();
    test_large_boundary_loop_fills();
    test_add_triangles_rolls_back();
    test_many_holes_fill_scales();
    test_fix_non_manifold_scales();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
