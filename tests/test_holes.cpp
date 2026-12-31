#include "check.hpp"
#include "repair_internal.hpp"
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
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using meshready::HalfedgeMesh;
using meshready::RepairReport;
using meshready::TriangleSoup;
using meshready::Vec3;

constexpr const char* kOuter = "boundary is the outer boundary of an open surface";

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

double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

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
    EXPECT(reason_is(report, 20, kOuter));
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
    EXPECT(reason_is(report, 24, kOuter));
    EXPECT(reason_is(report, 8, "exceeds max_boundary_edges"));
    expect_loops(mesh, {8, 24});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    expect_consistent_orientation(mesh.to_soup());
    expect_idempotent(mesh, 4);
}

// A lone triangle is an open piece: kept as it is, and capped only on request.
void test_orientation_of_a_single_triangle_cap() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_single_triangle(), false);
    const TriangleSoup before = mesh.to_soup();
    const RepairReport kept = meshready::fill_small_holes(mesh, 3);
    EXPECT_EQ(kept.holes_filled, 0);
    EXPECT(reason_is(kept, 3, kOuter));
    EXPECT(mesh.to_soup().faces == before.faces);
    const RepairReport report = meshready::fill_small_holes(mesh, 3, true);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 1);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT_EQ(mesh.boundary_loop_count(), 0);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.face_count(), 2);
    const TriangleSoup after = mesh.to_soup();
    EXPECT(face_normal(before, 0).z > 0.5);
    EXPECT(face_normal(after, 1).z < -0.5);
    EXPECT(dot(face_normal(after, 0), face_normal(after, 1)) < -0.5);
    expect_consistent_orientation(after);
    expect_idempotent(mesh, 3);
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

// Two open triangles of different size: neither is the hole of the other.
void test_two_open_triangles_are_kept() {
    TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {5, 0, 0}, {6, 0, 0}, {5, 1, 0},
    };
    soup.faces = {{0, 1, 2}, {3, 4, 5}};
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {3, 3});
    const RepairReport report = meshready::fill_small_holes(mesh, 10);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.outer_boundaries_kept, 2);
    EXPECT(report.largest_boundary_preserved);
    EXPECT(mesh.to_soup().faces == soup.faces);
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
    EXPECT(reason_is(report, 20, kOuter));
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
    const RepairReport report = meshready::fill_small_holes(mesh, 1000, true);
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

// A 2x2-cell hole whose bottom rim carries a dangling sliver triangle folded
// back over the surface, as scanner noise leaves at hole rims. The tip has no
// other face. Before the fix the dynamic program picked the back side of the
// sliver as an ear, add_triangle() rejected it, and the hole was reported as
// "could not insert patch".
TriangleSoup make_grid_hole_with_spike(int* tip_out) {
    TriangleSoup soup = make_grid(6, 6, {{2, 2, 2}, {3, 2, 2}, {2, 3, 2}, {3, 3, 2}});
    const auto index_of = [](int i, int j) { return j * 7 + i; };
    const int tip = static_cast<int>(soup.vertices.size());
    soup.vertices.push_back(Vec3{2.5, 1.6, 0.3});
    // The grid face below uses (3,2)->(2,2), so the sliver runs (2,2)->(3,2).
    soup.faces.push_back({index_of(2, 2), index_of(3, 2), tip});
    if (tip_out != nullptr) {
        *tip_out = tip;
    }
    return soup;
}

void test_hole_with_rim_spike_fills() {
    const TriangleSoup soup = make_grid_hole_with_spike(nullptr);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {9, 24});
    const int vertices_before = mesh.vertex_count();
    const int faces_before = mesh.face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, 32);
    EXPECT_EQ(report.rim_spike_faces_removed, 1);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 6);
    EXPECT(reason_is(report, 24, kOuter));
    expect_loops(mesh, {24});
    // The spike face and its tip are gone; the grid's centre vertex, unused
    // before the repair, is kept.
    EXPECT_EQ(mesh.vertex_count(), vertices_before - 1);
    EXPECT_EQ(mesh.face_count(), faces_before - 1 + 6);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);
    const TriangleSoup after = mesh.to_soup();
    expect_consistent_orientation(after);
    for (std::size_t face = after.faces.size() - 6; face < after.faces.size(); ++face) {
        EXPECT(face_normal(after, face).z > 0.5);
    }
    expect_idempotent(mesh, 32);
}

// The spike is left alone when its hole is not going to be filled, and on
// the largest boundary.
void test_rim_spike_kept_outside_filled_holes() {
    HalfedgeMesh small_limit = HalfedgeMesh::from_soup(make_grid_hole_with_spike(nullptr), false);
    const RepairReport skipped = meshready::fill_small_holes(small_limit, 8);
    EXPECT_EQ(skipped.rim_spike_faces_removed, 0);
    EXPECT_EQ(skipped.holes_filled, 0);
    EXPECT(reason_is(skipped, 9, "exceeds max_boundary_edges"));

    // Spike on the outer boundary of a grid with one small hole.
    TriangleSoup outer = make_grid(4, 4, {{2, 2, 0}});
    const int tip = static_cast<int>(outer.vertices.size());
    outer.vertices.push_back(Vec3{1.5, -0.4, 0.3});
    // Bottom edge face of cell (1,0) uses (1,0)->(2,0); the sliver reverses it.
    outer.faces.push_back({2, 1, tip});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(outer, false);
    const int faces_before = mesh.face_count();
    const RepairReport report = meshready::fill_small_holes(mesh, 8);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(mesh.face_count(), faces_before + 1);
}

// A chain of four slivers fanned around one rim vertex. Each lies nearly flat
// against the next, so none folds over its neighbor and all stay. The patch
// must still fill the hole, without reusing a sliver's base edge as a diagonal.
void test_hole_with_long_spike_chain_fills() {
    TriangleSoup soup = make_grid_hole_with_spike(nullptr);
    const int a = 2 * 7 + 2;
    int previous = static_cast<int>(soup.vertices.size()) - 1;
    const Vec3 tips[3] = {{2.3, 1.5, 0.5}, {2.1, 1.5, 0.6}, {1.9, 1.6, 0.7}};
    for (const Vec3& position : tips) {
        const int tip = static_cast<int>(soup.vertices.size());
        soup.vertices.push_back(position);
        soup.faces.push_back({a, previous, tip});
        previous = tip;
    }
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {12, 24});
    const RepairReport report = meshready::fill_small_holes(mesh, 32);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT_EQ(report.holes_filled, 1);
    expect_loops(mesh, {24});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(mesh.component_count(), 1);
    expect_consistent_orientation(mesh.to_soup());
}

// The flags must mark exactly the appended faces. Rim spike removal deletes
// faces at the start of the pass, so a face count taken before filling would
// leave the first new face unmarked.
void test_added_face_flags_after_spike_removal() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_grid_hole_with_spike(nullptr), false);
    const std::vector<std::array<int, 3>> before = mesh.to_soup().faces;
    const RepairReport report = meshready::fill_small_holes(mesh, 32);
    EXPECT_EQ(report.rim_spike_faces_removed, 1);
    EXPECT_EQ(report.faces_added, 6);
    const std::vector<unsigned char> flags = meshready::added_face_flags(mesh, report);
    EXPECT_EQ(flags.size(), static_cast<std::size_t>(mesh.face_count()));
    // The spike was the last input face and its tip the last vertex, so the
    // surviving faces keep their indices and are exactly the unmarked ones.
    const std::vector<std::array<int, 3>> after = mesh.to_soup().faces;
    for (std::size_t face = 0; face < flags.size(); ++face) {
        const bool existed = std::find(before.begin(), before.end(), after[face]) != before.end();
        EXPECT_EQ(static_cast<int>(flags[face]), existed ? 0 : 1);
    }
}

void test_added_face_flags_edge_cases() {
    // No filling: a default report marks nothing. Empty mesh: no flags.
    const HalfedgeMesh tetra = HalfedgeMesh::from_soup(make_tetrahedron(), false);
    EXPECT(meshready::added_face_flags(tetra, RepairReport{}) == std::vector<unsigned char>(4, 0));
    EXPECT(meshready::added_face_flags(HalfedgeMesh{}, RepairReport{}).empty());
    // A report that cannot belong to the mesh is an error, not an overrun.
    for (const int faces_added : {-1, 5}) {
        RepairReport wrong;
        wrong.faces_added = faces_added;
        bool threw = false;
        try {
            (void)meshready::added_face_flags(tetra, wrong);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        EXPECT(threw);
    }
}

// True when every triangle of `before` is still in `after`, by position.
bool keeps_all_faces(const TriangleSoup& before, const TriangleSoup& after) {
    const auto positions = [](const TriangleSoup& soup) {
        std::vector<std::array<double, 9>> faces;
        for (const std::array<int, 3>& face : soup.faces) {
            std::array<double, 9> item{};
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const Vec3& vertex = soup.vertices[static_cast<std::size_t>(face[corner])];
                item[corner * 3] = vertex.x;
                item[corner * 3 + 1] = vertex.y;
                item[corner * 3 + 2] = vertex.z;
            }
            faces.push_back(item);
        }
        std::sort(faces.begin(), faces.end());
        return faces;
    };
    const auto left = positions(before);
    const auto right = positions(after);
    return std::includes(right.begin(), right.end(), left.begin(), left.end());
}

void append_soup(TriangleSoup& soup, const TriangleSoup& extra, double offset_x) {
    const int base = static_cast<int>(soup.vertices.size());
    for (const Vec3& vertex : extra.vertices) {
        soup.vertices.push_back(Vec3{vertex.x + offset_x, vertex.y, vertex.z});
    }
    for (const std::array<int, 3>& face : extra.faces) {
        soup.faces.push_back({face[0] + base, face[1] + base, face[2] + base});
    }
}

// Healthy geometry that an earlier, purely topological rule deleted: every
// face of a small open island, and flat triangles on a hole rim.
void test_healthy_rim_faces_are_kept() {
    // A two-triangle square and a 3x1 strip, each beside a larger grid.
    for (const int cells : {1, 3}) {
        TriangleSoup soup = make_grid(6, 6, {});
        append_soup(soup, make_grid(cells, 1, {}), 20);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        EXPECT_EQ(mesh.component_count(), 2);
        const RepairReport report = meshready::fill_small_holes(mesh, 16);
        EXPECT_EQ(report.rim_spike_faces_removed, 0);
        // Not capped either: the island is an open piece of its own.
        EXPECT_EQ(report.holes_filled, 0);
        EXPECT_EQ(report.outer_boundaries_kept, 2);
        EXPECT(mesh.to_soup().faces == soup.faces);
        EXPECT_EQ(mesh.component_count(), 2);
    }

    // Two flat triangles in opposite corners of a 4x4-cell hole.
    std::vector<CellSkip> skips;
    for (int j = 2; j <= 5; ++j) {
        for (int i = 2; i <= 5; ++i) {
            const bool low = i == 5 && j == 2;
            const bool high = i == 2 && j == 5;
            skips.push_back({i, j, low ? 1 : (high ? 0 : 2)});
        }
    }
    const TriangleSoup rim = make_grid(8, 8, skips);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(rim, false);
    expect_loops(mesh, {14, 32});
    const RepairReport report = meshready::fill_small_holes(mesh, 16);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT(keeps_all_faces(rim, mesh.to_soup()));
    expect_loops(mesh, {32});
    expect_consistent_orientation(mesh.to_soup());
}

// make_grid_hole_with_spike with its spike turned to `degrees`: 0 continues
// the surface below into the hole, 180 lies flat on top of it. `height` is
// the distance of the tip from the base edge, whose length is 1.
TriangleSoup make_spike_at_angle(double degrees, double height) {
    int tip = 0;
    TriangleSoup soup = make_grid_hole_with_spike(&tip);
    const double angle = degrees * 3.14159265358979323846 / 180.0;
    soup.vertices[static_cast<std::size_t>(tip)] =
        Vec3{2.5, 2 + height * std::cos(angle), height * std::sin(angle)};
    return soup;
}

void test_spike_fold_threshold() {
    struct Case {
        double degrees;
        double height;
        int removed;  // as a rim spike
        int flap;     // as a rim flap (more than 90 degrees, and the patch bends less without it)
    };
    const Case cases[] = {
        {0, 0.4, 0, 0},    {90, 0.4, 0, 0},    {120, 0.4, 0, 1},  {134, 0.4, 0, 1},
        {136, 0.4, 1, 0},  {180, 0.4, 1, 0},
        {0, 0.01, 0, 0},     // flat needle: stays
        {170, 0.01, 1, 0},   // folded needle: goes
        {180, 1e-4, 0, 0},   // too thin for its normal to be trusted: stays
    };
    for (const Case& item : cases) {
        const TriangleSoup soup = make_spike_at_angle(item.degrees, item.height);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        const RepairReport report = meshready::fill_small_holes(mesh, 16);
        EXPECT_EQ(report.rim_spike_faces_removed, item.removed);
        EXPECT_EQ(report.rim_flap_faces_removed, item.flap);
        EXPECT_EQ(report.rim_flaps_removed, item.flap);
        EXPECT_EQ(report.holes_filled, 1);
        EXPECT_EQ(keeps_all_faces(soup, mesh.to_soup()), item.removed + item.flap == 0);
        EXPECT_EQ(mesh.face_count(),
                  static_cast<int>(soup.faces.size()) - item.removed - item.flap + report.faces_added);
        expect_consistent_orientation(mesh.to_soup());
    }
}

void test_folded_component_is_never_used_up() {
    // Two triangles folded nearly flat onto each other: each folds over the
    // other, and removing either would leave a scrap of the component.
    TriangleSoup soup = make_grid(6, 6, {});
    TriangleSoup book;
    book.vertices = {{0, 0, 0}, {1, 0, 0}, {0.5, 1, 0}, {0.5, 0.9, 0.2}};
    book.faces = {{0, 1, 2}, {1, 0, 3}};
    append_soup(soup, book, 20);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {4, 24});
    // Filling everything looks for spikes on the book as well.
    const RepairReport report = meshready::fill_small_holes(mesh, 16, true);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT(keeps_all_faces(soup, mesh.to_soup()));
    EXPECT_EQ(mesh.component_count(), 2);
}

// Grid with a closed slit along (4,2)-(5,2)-(6,2): the vertex (5,2) is doubled,
// so the slit is a four-edge loop with no area that cannot be triangulated.
// Its lower lip carries a folded spike, the last face. When with_hole is set,
// there is also a fillable 2x2-cell hole with its own spike, the face before.
TriangleSoup make_grid_with_spiked_slit(bool with_hole) {
    constexpr int kCells = 12;
    const auto index_of = [](int i, int j) { return j * (kCells + 1) + i; };
    std::vector<CellSkip> skips;
    if (with_hole) {
        skips = {{2, 6, 2}, {3, 6, 2}, {2, 7, 2}, {3, 7, 2}};
    }
    TriangleSoup soup = make_grid(kCells, kCells, skips);
    const int middle = index_of(5, 2);
    const int upper = static_cast<int>(soup.vertices.size());
    soup.vertices.push_back(soup.vertices[static_cast<std::size_t>(middle)]);
    for (std::array<int, 3>& face : soup.faces) {
        const bool above = std::any_of(face.begin(), face.end(),
                                       [&](int v) { return v < upper && v >= index_of(0, 3); });
        for (int& vertex : face) {
            if (above && vertex == middle) {
                vertex = upper;
            }
        }
    }
    if (with_hole) {
        soup.vertices.push_back(Vec3{2.5, 5.6, 0.3});
        soup.faces.push_back({index_of(2, 6), index_of(3, 6), static_cast<int>(soup.vertices.size()) - 1});
    }
    soup.vertices.push_back(Vec3{5.5, 1.6, 0.3});
    soup.faces.push_back({middle, index_of(6, 2), static_cast<int>(soup.vertices.size()) - 1});
    return soup;
}

// Spikes belong to their hole: a skipped hole keeps them and does not count
// them, and another hole in the same mesh is not affected.
void test_skipped_hole_keeps_its_spikes() {
    const TriangleSoup alone = make_grid_with_spiked_slit(false);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(alone, false);
    expect_loops(mesh, {5, 48});
    const RepairReport report = meshready::fill_small_holes(mesh, 16);
    EXPECT(reason_is(report, 5, "cannot triangulate boundary"));
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT(mesh.to_soup().vertices == alone.vertices);
    EXPECT(mesh.to_soup().faces == alone.faces);

    const TriangleSoup both = make_grid_with_spiked_slit(true);
    HalfedgeMesh mixed = HalfedgeMesh::from_soup(both, false);
    expect_loops(mixed, {5, 9, 48});
    const RepairReport mixed_report = meshready::fill_small_holes(mixed, 16);
    EXPECT(reason_is(mixed_report, 5, "cannot triangulate boundary"));
    EXPECT_EQ(mixed_report.rim_spike_faces_removed, 1);
    EXPECT_EQ(mixed_report.holes_filled, 1);
    EXPECT_EQ(mixed_report.faces_added, 6);
    expect_loops(mixed, {5, 48});
    EXPECT_EQ(mixed.face_count(), static_cast<int>(both.faces.size()) - 1 + 6);
    // Only the filled hole's spike, the second to last face, is gone.
    TriangleSoup expected = both;
    expected.faces.erase(expected.faces.end() - 2);
    EXPECT(keeps_all_faces(expected, mixed.to_soup()));
}

// fill_small_holes checks diagonals before it plans a patch, so it does not
// produce one that fails to insert next to a spike. Hand one over directly.
void test_failed_insertion_restores_spikes() {
    const TriangleSoup soup = make_grid_with_spiked_slit(true);
    const int faces = static_cast<int>(soup.faces.size());
    const auto index_of = [](int i, int j) { return j * 13 + i; };
    meshready::detail::HolePatch good;
    good.spike_faces = {faces - 2};
    good.triangles = {{index_of(2, 6), index_of(3, 6), index_of(2, 7)}};
    meshready::detail::HolePatch bad;
    bad.spike_faces = {faces - 1};
    // The first triangle fits; the second reuses an interior edge.
    bad.triangles = {{index_of(5, 2), index_of(6, 2), 169},
                     {index_of(8, 8), index_of(9, 8), index_of(9, 9)}};

    HalfedgeMesh only_bad = HalfedgeMesh::from_soup(soup, false);
    EXPECT(meshready::detail::apply_hole_patches(only_bad, {bad}) == std::vector<bool>({false}));
    EXPECT(only_bad.to_soup().vertices == soup.vertices);
    EXPECT(only_bad.to_soup().faces == soup.faces);

    HalfedgeMesh only_good = HalfedgeMesh::from_soup(soup, false);
    EXPECT(meshready::detail::apply_hole_patches(only_good, {good}) == std::vector<bool>({true}));
    EXPECT_EQ(only_good.face_count(), faces - 1 + 1);
    for (const bool good_first : {true, false}) {
        HalfedgeMesh both = HalfedgeMesh::from_soup(soup, false);
        const std::vector<meshready::detail::HolePatch> patches =
            good_first ? std::vector<meshready::detail::HolePatch>{good, bad}
                       : std::vector<meshready::detail::HolePatch>{bad, good};
        const std::vector<bool> applied = meshready::detail::apply_hole_patches(both, patches);
        EXPECT(applied == std::vector<bool>({good_first, !good_first}));
        both.validate_invariants();
        // Exactly the result of the good patch alone.
        EXPECT(both.to_soup().vertices == only_good.to_soup().vertices);
        EXPECT(both.to_soup().faces == only_good.to_soup().faces);
    }
}

// Flat ring between a coarse 8-edge rim of radius 10 and a 32-edge hole whose
// radius alternates between the two values.
TriangleSoup make_ring(double hole_radius, double other_hole_radius) {
    constexpr double kTurn = 6.28318530717958647692;
    TriangleSoup soup;
    for (int i = 0; i < 8; ++i) {
        soup.vertices.push_back(Vec3{10 * std::cos(kTurn * i / 8), 10 * std::sin(kTurn * i / 8), 0});
    }
    for (int i = 0; i < 32; ++i) {
        const double radius = i % 2 == 0 ? hole_radius : other_hole_radius;
        soup.vertices.push_back(
            Vec3{radius * std::cos(kTurn * i / 32), radius * std::sin(kTurn * i / 32), 0});
    }
    for (int i = 0; i < 32; ++i) {
        const int rim = ((i + 2) / 4) % 8;
        soup.faces.push_back({rim, 8 + (i + 1) % 32, 8 + i});
        if (((i + 3) / 4) % 8 != rim) {
            soup.faces.push_back({rim, (rim + 1) % 8, 8 + (i + 1) % 32});
        }
    }
    return soup;
}

// The hole has four times the edges of the rim, and in the second mesh also
// the longer perimeter. It is still the hole.
void test_hole_with_more_edges_than_the_rim() {
    for (const double other : {4.0, 6.5}) {
        const TriangleSoup soup = make_ring(4.0, other);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        expect_loops(mesh, {8, 32});
        EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
        double rim = 0;
        double hole = 0;
        for (const HalfedgeMesh::BoundaryLoop& loop : mesh.boundary_loops()) {
            (loop.vertices.size() == 8 ? rim : hole) = loop.perimeter;
        }
        EXPECT_EQ(hole > rim, other > 4.0);
        const RepairReport report = meshready::fill_small_holes(mesh, 64);
        EXPECT_EQ(report.holes_filled, 1);
        EXPECT_EQ(report.faces_added, 30);
        EXPECT_EQ(report.outer_boundaries_kept, 1);
        EXPECT(reason_is(report, 8, kOuter));
        expect_loops(mesh, {8});
        EXPECT(keeps_all_faces(soup, mesh.to_soup()));
        expect_consistent_orientation(mesh.to_soup());
        expect_idempotent(mesh, 64);
    }
}

// Unit sphere from the angle `open_degrees` around the north pole down to the
// south pole, 24 segments around. 0 gives a closed sphere. Cells in `skips`
// (segment, band) are left out.
TriangleSoup make_sphere(double open_degrees, const std::vector<CellSkip>& skips = {}) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr int kSegments = 24;
    constexpr int kBands = 12;
    TriangleSoup soup;
    const double start = open_degrees * kPi / 180;
    const bool closed = open_degrees <= 0;
    for (int band = 0; band < kBands; ++band) {
        const double angle = closed ? kPi * (band + 1) / (kBands + 1)
                                    : start + (kPi - start) * band / kBands;
        for (int i = 0; i < kSegments; ++i) {
            const double around = 2 * kPi * i / kSegments;
            soup.vertices.push_back(Vec3{std::sin(angle) * std::cos(around),
                                         std::sin(angle) * std::sin(around), std::cos(angle)});
        }
    }
    const int south = static_cast<int>(soup.vertices.size());
    soup.vertices.push_back(Vec3{0, 0, -1});
    const auto index_of = [](int i, int band) { return band * kSegments + i % kSegments; };
    for (int band = 0; band + 1 < kBands; ++band) {
        for (int i = 0; i < kSegments; ++i) {
            if (std::any_of(skips.begin(), skips.end(), [&](const CellSkip& skip) {
                    return skip.i == i && skip.j == band;
                })) {
                continue;
            }
            soup.faces.push_back({index_of(i, band), index_of(i, band + 1), index_of(i + 1, band + 1)});
            soup.faces.push_back({index_of(i, band), index_of(i + 1, band + 1), index_of(i + 1, band)});
        }
    }
    for (int i = 0; i < kSegments; ++i) {
        soup.faces.push_back({index_of(i, kBands - 1), south, index_of(i + 1, kBands - 1)});
    }
    if (closed) {
        soup.vertices.push_back(Vec3{0, 0, 1});
        for (int i = 0; i < kSegments; ++i) {
            soup.faces.push_back({south + 1, index_of(i, 0), index_of(i + 1, 0)});
        }
    }
    return soup;
}

// One loop per piece: a hole when the piece is otherwise closed, an outer
// boundary when the opening is large. The limit for a sphere is 60 degrees.
void test_lone_loop_is_judged_by_its_opening() {
    struct Case {
        double degrees;
        bool filled;
    };
    for (const Case& item : {Case{10, true}, Case{45, true}, Case{58, true}, Case{62, false},
                             Case{90, false}, Case{150, false}}) {
        const TriangleSoup soup = make_sphere(item.degrees);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        expect_loops(mesh, {24});
        const RepairReport report = meshready::fill_small_holes(mesh, 64);
        EXPECT_EQ(report.holes_filled, item.filled ? 1 : 0);
        EXPECT_EQ(report.outer_boundaries_kept, item.filled ? 0 : 1);
        EXPECT_EQ(mesh.boundary_loop_count(), item.filled ? 0 : 1);
        expect_consistent_orientation(mesh.to_soup());
        expect_idempotent(mesh, 64);
    }

    // Tall tube wall with a slit down its side. The boundary runs around both
    // ends in opposite directions, so its enclosed vector area nearly cancels;
    // the piece is wide open all the same.
    TriangleSoup curled = make_grid(23, 12, {});
    for (Vec3& vertex : curled.vertices) {
        const double angle = vertex.x * 6.28318530717958647692 / 24;
        vertex = Vec3{4 * std::cos(angle), 4 * std::sin(angle), vertex.y};
    }
    HalfedgeMesh tube = HalfedgeMesh::from_soup(curled, false);
    expect_loops(tube, {70});
    const RepairReport report = meshready::fill_small_holes(tube, 128);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT(reason_is(report, 70, kOuter));
}

// All holes of a closed piece are holes, the largest included.
void test_closed_piece_with_several_holes_closes() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(
        make_sphere(0, {{2, 5, 2}, {3, 5, 2}, {10, 4, 2}, {18, 7, 2}}), false);
    expect_loops(mesh, {4, 4, 6});
    const RepairReport report = meshready::fill_small_holes(mesh, 16);
    EXPECT_EQ(report.holes_filled, 3);
    EXPECT_EQ(report.outer_boundaries_kept, 0);
    EXPECT(!report.largest_boundary_preserved);
    EXPECT_EQ(mesh.boundary_edge_count(), 0);
    expect_consistent_orientation(mesh.to_soup());
}

// The only hole of a closed piece is cleaned and filled like any other.
void test_lone_hole_with_spike_closes() {
    TriangleSoup soup = make_sphere(0, {{0, 5, 2}, {1, 5, 2}, {0, 6, 2}, {1, 6, 2}});
    // Folded outward over the cell above the hole, on the edge (0,5)-(1,5).
    const Vec3 a = soup.vertices[5 * 24];
    const Vec3 b = soup.vertices[5 * 24 + 1];
    soup.vertices.push_back(Vec3{0.53 * (a.x + b.x), 0.53 * (a.y + b.y), 0.53 * (a.z + b.z) + 0.12});
    soup.faces.push_back({5 * 24 + 1, 5 * 24, static_cast<int>(soup.vertices.size()) - 1});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {9});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const RepairReport report = meshready::fill_small_holes(mesh, 16);
    EXPECT_EQ(report.boundary_loops_found, 1);
    EXPECT_EQ(report.rim_spike_faces_removed, 1);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 6);
    EXPECT(meshready::is_closed_shell(mesh.stats()));
    expect_consistent_orientation(mesh.to_soup());
}

// A fin on one rim edge makes that edge non-manifold. The boundary walk cannot
// pass it, so the rim is no loop at all. The hole must not take its place.
void test_broken_outer_boundary() {
    const auto with_fin = [](TriangleSoup soup) {
        const int fin = static_cast<int>(soup.vertices.size());
        soup.vertices.push_back(Vec3{2.5, -0.5, 0.5});
        soup.vertices.push_back(Vec3{2.5, -0.5, -0.5});
        soup.faces.push_back({3, 2, fin});
        soup.faces.push_back({3, 2, fin + 1});
        return soup;
    };
    const TriangleSoup small = with_fin(make_grid(8, 8, {{4, 4, 2}}));
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(small, false);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 1);
    const int rim_edges = mesh.boundary_edge_count() - 4;
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 2);
    EXPECT_EQ(mesh.boundary_edge_count(), rim_edges);
    EXPECT(keeps_all_faces(small, mesh.to_soup()));
    expect_idempotent(mesh, 128);

    // An opening that could itself be the outer boundary is left alone.
    std::vector<CellSkip> skips;
    for (int j = 1; j < 7; ++j) {
        for (int i = 1; i < 7; ++i) {
            skips.push_back({i, j, 2});
        }
    }
    const TriangleSoup large = with_fin(make_grid(8, 8, skips));
    HalfedgeMesh frame = HalfedgeMesh::from_soup(large, false);
    const RepairReport kept = meshready::fill_small_holes(frame, 128);
    EXPECT_EQ(kept.holes_filled, 0);
    EXPECT(reason_is(kept, 24, "large opening beside a broken outer boundary"));
    EXPECT(frame.to_soup().faces == large.faces);
}

// Every open piece keeps its own outer boundary, whatever its size and place
// in the file, and every hole in every piece is filled in the same run.
void test_multiple_open_pieces() {
    for (const bool reversed : {false, true}) {
        const std::vector<TriangleSoup> pieces = {
            make_grid(8, 8, {{3, 3, 2}}),               // rim 32, hole 4
            make_grid(3, 3, {{1, 1, 0}}),               // rim 12, hole 3
            make_grid(2, 1, {}),                        // rim 6
            make_sphere(0, {{2, 5, 2}, {3, 5, 2}}),     // closed, hole 6
        };
        TriangleSoup soup;
        for (std::size_t index = 0; index < pieces.size(); ++index) {
            append_soup(soup, pieces[reversed ? pieces.size() - 1 - index : index],
                        20.0 * static_cast<double>(index));
        }
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        expect_loops(mesh, {3, 4, 6, 6, 12, 32});
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(report.holes_filled, 3);
        EXPECT_EQ(report.faces_added, 1 + 2 + 4);
        EXPECT_EQ(report.holes_skipped, 3);
        EXPECT_EQ(report.outer_boundaries_kept, 3);
        expect_loops(mesh, {6, 12, 32});
        EXPECT_EQ(mesh.component_count(), 4);
        EXPECT(keeps_all_faces(soup, mesh.to_soup()));
        expect_consistent_orientation(mesh.to_soup());
        expect_idempotent(mesh, 128);
    }
}

// fill_outer_boundaries closes the open pieces too, within the edge limit.
void test_fill_outer_boundaries_option() {
    TriangleSoup soup = make_grid(6, 6, {{2, 2, 0}});
    append_soup(soup, make_grid(1, 1, {}), 20);
    HalfedgeMesh limited = HalfedgeMesh::from_soup(soup, false);
    const RepairReport some = meshready::fill_small_holes(limited, 16, true);
    EXPECT_EQ(some.holes_filled, 2);
    EXPECT_EQ(some.outer_boundaries_kept, 0);
    EXPECT(reason_is(some, 24, "exceeds max_boundary_edges"));
    HalfedgeMesh all = HalfedgeMesh::from_soup(soup, false);
    const RepairReport every = meshready::fill_small_holes(all, 32, true);
    EXPECT_EQ(every.holes_filled, 3);
    EXPECT(meshready::is_closed_shell(all.stats()));
    expect_consistent_orientation(all.to_soup());
}

// --- Twisted loops ----------------------------------------------------------

// Uniform value in [-1, 1) from integers, the same on every platform.
double hashed_unit(std::uint64_t seed, int i, int j, int axis) {
    std::uint64_t z = seed * 0x9E3779B97F4A7C15ULL + (static_cast<std::uint64_t>(i) << 40) +
                      (static_cast<std::uint64_t>(j) << 20) + static_cast<std::uint64_t>(axis);
    z += 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    return static_cast<double>(z >> 11) / static_cast<double>(1ULL << 53) * 2.0 - 1.0;
}

struct CrestHole {
    double half_angle = 0.05;  // each wall leans this far from vertical (radians)
    double radius = 0.05;      // rounding of the crest
    int below_a = 1;           // hole rows on side A of the crest
    int below_b = 2;           // hole rows on side B
    int length = 5;            // hole cells along the crest
    double jitter = 0.1;       // vertex noise, as a fraction of the cell size
    std::uint64_t seed = 0;
};

// A thin ridge, like the cutting edge of an incisor: two nearly parallel walls
// joined by a rounded crest, 20 cells along the crest and 40 across, cell size
// 0.2. A hole wraps over the crest, and every vertex carries a little noise.
// Seen along the hole's average normal the noisy walls overlap, so no patch
// can face that one direction everywhere.
TriangleSoup make_crest_hole(const CrestHole& hole) {
    constexpr int kAlong = 20;
    constexpr int kAcross = 40;
    constexpr double kCell = 0.2;
    constexpr double kPi = 3.14159265358979323846;
    const double arc = hole.radius * (kPi / 2 - hole.half_angle);
    const auto profile = [&](double s, double& y, double& z) {
        const double a = std::abs(s);
        const double sign = s < 0 ? -1.0 : 1.0;
        if (a <= arc) {
            y = sign * hole.radius * std::sin(a / hole.radius);
            z = hole.radius * std::cos(a / hole.radius) - hole.radius;
            return;
        }
        const double t = kPi / 2 - hole.half_angle;
        const double wall = a - arc;
        y = sign * (hole.radius * std::sin(t) + wall * std::sin(hole.half_angle));
        z = hole.radius * std::cos(t) - hole.radius - wall * std::cos(hole.half_angle);
    };
    TriangleSoup soup;
    const double noise = hole.jitter * kCell;
    for (int j = 0; j <= kAcross; ++j) {
        for (int i = 0; i <= kAlong; ++i) {
            double y = 0;
            double z = 0;
            profile((j - kAcross / 2) * kCell, y, z);
            soup.vertices.push_back(Vec3{static_cast<float>(i * kCell + noise * hashed_unit(hole.seed, i, j, 0)),
                                         static_cast<float>(y + noise * hashed_unit(hole.seed, i, j, 1)),
                                         static_cast<float>(z + noise * hashed_unit(hole.seed, i, j, 2))});
        }
    }
    const auto index_of = [](int i, int j) { return j * (kAlong + 1) + i; };
    for (int j = 0; j < kAcross; ++j) {
        for (int i = 0; i < kAlong; ++i) {
            if (i >= 6 && i < 6 + hole.length && j >= kAcross / 2 - hole.below_a &&
                j < kAcross / 2 + hole.below_b) {
                continue;
            }
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j), index_of(i + 1, j + 1)});
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j + 1), index_of(i, j + 1)});
        }
    }
    return soup;
}

struct DPoint {
    double x = 0;
    double y = 0;
    double z = 0;
};

DPoint point_of(const TriangleSoup& soup, int vertex) {
    const Vec3& v = soup.vertices[static_cast<std::size_t>(vertex)];
    return DPoint{v.x, v.y, v.z};
}

DPoint minus(const DPoint& a, const DPoint& b) { return DPoint{a.x - b.x, a.y - b.y, a.z - b.z}; }

DPoint cross_of(const DPoint& a, const DPoint& b) {
    return DPoint{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot_of(const DPoint& a, const DPoint& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

double norm_of(const DPoint& a) { return std::sqrt(dot_of(a, a)); }

DPoint normal_of(const TriangleSoup& soup, const std::array<int, 3>& face) {
    const DPoint a = point_of(soup, face[0]);
    return cross_of(minus(point_of(soup, face[1]), a), minus(point_of(soup, face[2]), a));
}

// Brute-force test written independently of the library: segment p-q passes
// through the inside of triangle a-b-c.
bool segment_pierces(const DPoint& p, const DPoint& q, const DPoint& a, const DPoint& b, const DPoint& c) {
    const DPoint e1 = minus(b, a);
    const DPoint e2 = minus(c, a);
    const DPoint d = minus(q, p);
    const DPoint h = cross_of(d, e2);
    const double det = dot_of(e1, h);
    if (std::abs(det) < 1e-12 * norm_of(e1) * norm_of(e2) * norm_of(d)) {
        return false;
    }
    const DPoint s = minus(p, a);
    const double u = dot_of(s, h) / det;
    const DPoint w = cross_of(s, e1);
    const double v = dot_of(d, w) / det;
    const double t = dot_of(e2, w) / det;
    return u > 1e-7 && v > 1e-7 && u + v < 1 - 1e-7 && t > 1e-7 && t < 1 - 1e-7;
}

bool faces_cross(const TriangleSoup& soup, const std::array<int, 3>& first, const std::array<int, 3>& second) {
    int shared = 0;
    for (const int a : first) {
        shared += static_cast<int>(std::count(second.begin(), second.end(), a));
    }
    if (shared >= 2) {
        return false;
    }
    for (int pass = 0; pass < 2; ++pass) {
        const std::array<int, 3>& edges = pass == 0 ? first : second;
        const std::array<int, 3>& face = pass == 0 ? second : first;
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int from = edges[corner];
            const int to = edges[(corner + 1) % 3];
            if (std::count(face.begin(), face.end(), from) != 0 || std::count(face.begin(), face.end(), to) != 0) {
                continue;
            }
            if (segment_pierces(point_of(soup, from), point_of(soup, to), point_of(soup, face[0]),
                                point_of(soup, face[1]), point_of(soup, face[2]))) {
                return true;
            }
        }
    }
    return false;
}

// The new faces (the last `added`) have area, do not fold back over any face
// they share an edge with (normals at most 135 degrees apart), and do not pass
// through any face of the mesh.
void expect_clean_patch(const TriangleSoup& soup, int added) {
    const int first = static_cast<int>(soup.faces.size()) - added;
    constexpr double kFoldCosine = -0.70710678118654752440;
    for (int face = first; face < static_cast<int>(soup.faces.size()); ++face) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        const DPoint normal = normal_of(soup, corners);
        EXPECT(0.5 * norm_of(normal) > 1e-14);
        for (int other = 0; other < static_cast<int>(soup.faces.size()); ++other) {
            if (other == face) {
                continue;
            }
            const std::array<int, 3>& near = soup.faces[static_cast<std::size_t>(other)];
            int shared = 0;
            for (const int vertex : corners) {
                shared += static_cast<int>(std::count(near.begin(), near.end(), vertex));
            }
            if (shared == 2) {
                const DPoint neighbor = normal_of(soup, near);
                EXPECT(dot_of(normal, neighbor) >= kFoldCosine * norm_of(normal) * norm_of(neighbor));
            }
            EXPECT(!faces_cross(soup, corners, near));
        }
    }
}

// A hole wrapped over a thin noisy crest used to be skipped as "cannot
// triangulate boundary". It is now closed with a patch that does not fold
// back or pass through the mesh, and the surface around it is unchanged.
void test_twisted_loop_on_thin_crest_fills() {
    const TriangleSoup soup = make_crest_hole(CrestHole{});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {16, 120});
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.faces_added, 14);
    EXPECT_EQ(report.outer_boundaries_kept, 1);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 120, kOuter));
    expect_loops(mesh, {120});
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const TriangleSoup after = mesh.to_soup();
    EXPECT(keeps_all_faces(soup, after));
    EXPECT(after.vertices == soup.vertices);
    expect_consistent_orientation(after);
    expect_clean_patch(after, report.faces_added);
    expect_idempotent(mesh, 128);
}

// The same kind of hole across a range of crest shapes, hole sizes and noise
// levels: every one closes, and every patch is clean.
void test_twisted_loops_close_cleanly() {
    int cases = 0;
    for (const double half_angle : {0.05, 0.3}) {
        for (const double radius : {0.05, 0.5}) {
            for (const int below_a : {1, 3, 6}) {
                for (const int below_b : {2, 5}) {
                    for (const double jitter : {0.1, 0.2}) {
                        CrestHole hole;
                        hole.half_angle = half_angle;
                        hole.radius = radius;
                        hole.below_a = below_a;
                        hole.below_b = below_b;
                        hole.length = 3 + (cases % 3) * 2;
                        hole.jitter = jitter;
                        hole.seed = static_cast<std::uint64_t>(cases);
                        ++cases;
                        const TriangleSoup soup = make_crest_hole(hole);
                        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
                        const RepairReport report = meshready::fill_small_holes(mesh, 128);
                        EXPECT_EQ(report.holes_filled, 1);
                        EXPECT_EQ(report.holes_skipped, 1);
                        EXPECT_EQ(mesh.boundary_loop_count(), 1);
                        EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
                        const TriangleSoup after = mesh.to_soup();
                        EXPECT(keeps_all_faces(soup, after));
                        expect_clean_patch(after, report.faces_added);
                    }
                }
            }
        }
    }
}

// The second attempt is only used when its patch is clean. Here a separate
// thin plate stands across the hole, so any patch would pass through it: the
// hole stays open and the mesh is unchanged.
void test_twisted_loop_blocked_by_other_face_stays_open() {
    TriangleSoup soup = make_crest_hole(CrestHole{});
    TriangleSoup plate;
    // A triangle across the crest at x = 1.5 (mid-hole), from well above the
    // crest down through both walls.
    plate.vertices = {{1.5f, -1.0f, -1.5f}, {1.5f, 1.0f, -1.5f}, {1.5f, 0.0f, 1.0f}};
    plate.faces = {{0, 1, 2}};
    append_soup(soup, plate, 0.0);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT(reason_is(report, 16, "cannot triangulate boundary"));
    EXPECT(mesh.to_soup().faces == soup.faces);
}

// --- Thin strips at the outer edge ------------------------------------------

// A 20 x 12 grid whose outer edge runs along j = 0. A slit hole (one cell
// high, cells i 5..12) sits `rows` cell rows in from the edge, and the strip
// of faces between the slit and the edge curls up and over the slit, like a
// scanner's ragged edge. The hole folds over itself, so no clean patch exists.
TriangleSoup make_curled_edge_strip(int rows) {
    constexpr int kCells = 20;
    constexpr int kRows = 12;
    const double push = 2.0 + rows;
    TriangleSoup soup;
    for (int j = 0; j <= kRows; ++j) {
        for (int i = 0; i <= kCells; ++i) {
            double y = j;
            double z = 0;
            if (i >= 6 && i <= 12 && j <= rows) {
                const double t = static_cast<double>(j) / rows;
                y = j + push * t;
                z = 2.0 * t;
            }
            soup.vertices.push_back(Vec3{static_cast<float>(i), static_cast<float>(y), static_cast<float>(z)});
        }
    }
    const auto index_of = [](int i, int j) { return j * (kCells + 1) + i; };
    for (int j = 0; j < kRows; ++j) {
        for (int i = 0; i < kCells; ++i) {
            if (j == rows && i >= 5 && i < 13) {
                continue;
            }
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j), index_of(i + 1, j + 1)});
            soup.faces.push_back({index_of(i, j), index_of(i + 1, j + 1), index_of(i, j + 1)});
        }
    }
    return soup;
}

// The slit cannot be patched, so the curled strip between it and the outer
// edge is removed and the slit becomes part of the outer edge. Nothing else
// changes.
void test_curled_edge_strip_is_removed() {
    const TriangleSoup soup = make_curled_edge_strip(1);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    expect_loops(mesh, {18, 64});
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 0);
    EXPECT_EQ(report.faces_added, 0);
    EXPECT_EQ(report.edge_strips_removed, 1);
    EXPECT_EQ(report.edge_strip_faces_removed, 17);
    EXPECT_EQ(report.holes_skipped, 1);
    EXPECT(reason_is(report, 64, kOuter));
    EXPECT_EQ(static_cast<int>(report.edge_strips.size()), 1);
    if (report.edge_strips.size() == 1) {
        const meshready::EdgeStrip& strip = report.edge_strips[0];
        EXPECT_EQ(strip.hole_edges, 18);
        EXPECT_EQ(strip.faces, 17);
        // Only the edge rows near the slit: x from 4 to 13, y from 0 to 4.
        EXPECT(strip.min[0] >= 4 && strip.max[0] <= 13);
        EXPECT(strip.min[1] >= 0 && strip.max[1] <= 4);
    }
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.component_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const TriangleSoup after = mesh.to_soup();
    EXPECT_EQ(static_cast<int>(after.faces.size()), static_cast<int>(soup.faces.size()) - 17);
    // Every face left is an original face.
    EXPECT(keeps_all_faces(after, soup));
    expect_consistent_orientation(after);
    expect_idempotent(mesh, 128);
}

// Strips up to three rows wide are removed; a wider one is real scan data and
// stays, with the hole skipped as before.
void test_wide_edge_strip_is_kept() {
    for (int rows = 2; rows <= 3; ++rows) {
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_curled_edge_strip(rows), false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(report.edge_strips_removed, 1);
        EXPECT_EQ(mesh.boundary_loop_count(), 1);
        EXPECT_EQ(mesh.component_count(), 1);
    }
    const TriangleSoup wide = make_curled_edge_strip(4);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(wide, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.edge_strips_removed, 0);
    EXPECT_EQ(report.edge_strip_faces_removed, 0);
    EXPECT(reason_is(report, 18, "cannot triangulate boundary"));
    EXPECT(mesh.to_soup().faces == wide.faces);
}

// The removed strip is listed in the JSON report.
void test_edge_strip_in_report_json() {
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_curled_edge_strip(1), false);
    meshready::StatsReport stats;
    stats.input_format = "ply_binary_little_endian";
    stats.output_format = "ply_binary_little_endian";
    stats.fill_holes_applied = true;
    stats.fill_holes = meshready::fill_small_holes(mesh, 128);
    stats.stats = mesh.stats();
    const std::string text = meshready::stats_report_json(stats);
    EXPECT(text.find("\"edge_strips_removed\": 1") != std::string::npos);
    EXPECT(text.find("\"edge_strip_faces_removed\": 17") != std::string::npos);
    EXPECT(text.find("{\"hole_edges\": 18, \"faces\": 17, \"min\": [") != std::string::npos);
}

// --- Patches on curved surfaces ---------------------------------------------

struct BumpHole {
    double height = 1.5;  // of a round bump of width 1 (Gaussian sigma)
    double hole_x = 0;    // hole centre, on the bump's axis by default
    double radius = 1.0;  // faces whose centre is closer than this are removed
    double raise = 0;     // lift one rim vertex by this much
    std::uint64_t seed = 0;
};

// A round bump, like a cusp, on a 32 x 32 grid of cell 0.25 with every inner
// vertex moved by up to a quarter cell, and a round hole cut into it. With
// `raise`, the rim vertex nearest (hole_x + radius, 0) sticks up out of the
// surface: the sharp rim corner a noisy scan leaves at a hole.
TriangleSoup make_bump_hole(const BumpHole& hole) {
    constexpr int kCells = 32;
    constexpr double kCell = 0.25;
    constexpr double kHalf = kCells * kCell / 2;
    TriangleSoup soup;
    for (int j = 0; j <= kCells; ++j) {
        for (int i = 0; i <= kCells; ++i) {
            const bool inner = i > 0 && i < kCells && j > 0 && j < kCells;
            const double x = -kHalf + i * kCell + (inner ? 0.25 * kCell * hashed_unit(hole.seed, i, j, 0) : 0.0);
            const double y = -kHalf + j * kCell + (inner ? 0.25 * kCell * hashed_unit(hole.seed, i, j, 1) : 0.0);
            const double z = hole.height * std::exp(-(x * x + y * y) / 2);
            soup.vertices.push_back(Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
        }
    }
    const auto index_of = [](int i, int j) { return j * (kCells + 1) + i; };
    for (int j = 0; j < kCells; ++j) {
        for (int i = 0; i < kCells; ++i) {
            const int a = index_of(i, j);
            const int b = index_of(i + 1, j);
            const int c = index_of(i + 1, j + 1);
            const int d = index_of(i, j + 1);
            const std::array<std::array<int, 3>, 2> cell =
                (i + j) % 2 != 0 ? std::array<std::array<int, 3>, 2>{{{a, b, c}, {a, c, d}}}
                                 : std::array<std::array<int, 3>, 2>{{{a, b, d}, {b, c, d}}};
            for (const std::array<int, 3>& face : cell) {
                double cx = 0;
                double cy = 0;
                for (const int vertex : face) {
                    cx += soup.vertices[static_cast<std::size_t>(vertex)].x / 3;
                    cy += soup.vertices[static_cast<std::size_t>(vertex)].y / 3;
                }
                if (std::hypot(cx - hole.hole_x, cy) >= hole.radius) {
                    soup.faces.push_back(face);
                }
            }
        }
    }
    if (hole.raise != 0) {
        std::vector<int> faces_at(soup.vertices.size(), 0);
        for (const std::array<int, 3>& face : soup.faces) {
            for (const int vertex : face) {
                ++faces_at[static_cast<std::size_t>(vertex)];
            }
        }
        int best = -1;
        double best_distance = 1e9;
        for (std::size_t vertex = 0; vertex < soup.vertices.size(); ++vertex) {
            const Vec3& p = soup.vertices[vertex];
            const double from_centre = std::hypot(p.x - hole.hole_x, p.y);
            const double from_target = std::hypot(p.x - (hole.hole_x + hole.radius), p.y);
            if (faces_at[vertex] > 0 && from_centre < hole.radius + 0.7 * kCell && from_target < best_distance) {
                best = static_cast<int>(vertex);
                best_distance = from_target;
            }
        }
        soup.vertices[static_cast<std::size_t>(best)].z += static_cast<float>(hole.raise);
    }
    return soup;
}

// Sharpest bend, in degrees, between two faces that share an edge where at
// least one of them is among the last `added` faces: the patch against
// itself and against the faces around the hole.
double patch_bend_degrees(const TriangleSoup& soup, int added) {
    const int first = static_cast<int>(soup.faces.size()) - added;
    std::vector<std::pair<std::uint64_t, int>> edges;
    for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int lo = std::min(corners[corner], corners[(corner + 1) % 3]);
            const int hi = std::max(corners[corner], corners[(corner + 1) % 3]);
            edges.push_back({(static_cast<std::uint64_t>(static_cast<std::uint32_t>(lo)) << 32) |
                                 static_cast<std::uint32_t>(hi),
                             face});
        }
    }
    std::sort(edges.begin(), edges.end());
    double worst = 0;
    for (std::size_t index = 0; index + 1 < edges.size(); ++index) {
        if (edges[index].first != edges[index + 1].first) {
            continue;
        }
        const int left = edges[index].second;
        const int right = edges[index + 1].second;
        if (left < first && right < first) {
            continue;
        }
        const DPoint a = normal_of(soup, soup.faces[static_cast<std::size_t>(left)]);
        const DPoint b = normal_of(soup, soup.faces[static_cast<std::size_t>(right)]);
        const double cosine = std::max(-1.0, std::min(1.0, dot_of(a, b) / (norm_of(a) * norm_of(b))));
        worst = std::max(worst, std::acos(cosine) * 180.0 / 3.14159265358979323846);
    }
    return worst;
}

// The old vertices keep their positions and indices; new ones come after.
bool keeps_old_vertices(const TriangleSoup& before, const TriangleSoup& after) {
    return after.vertices.size() >= before.vertices.size() &&
           std::equal(before.vertices.begin(), before.vertices.end(), after.vertices.begin());
}

void expect_fills_bump(const BumpHole& hole, double max_bend, double& bend) {
    const TriangleSoup soup = make_bump_hole(hole);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.outer_boundaries_kept, 1);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const TriangleSoup after = mesh.to_soup();
    EXPECT_EQ(static_cast<int>(after.vertices.size()),
              static_cast<int>(soup.vertices.size()) + report.vertices_added);
    EXPECT(keeps_old_vertices(soup, after));
    EXPECT(keeps_all_faces(soup, after));
    expect_consistent_orientation(after);
    expect_clean_patch(after, report.faces_added);
    bend = patch_bend_degrees(after, report.faces_added);
    if (!(bend < max_bend)) {
        std::cerr << "bump height " << hole.height << " hole at " << hole.hole_x << " radius " << hole.radius
                  << " raise " << hole.raise << " seed " << hole.seed << ": patch bends " << bend
                  << " degrees, limit " << max_bend << "\n";
        ++g_failures;
    }
    expect_idempotent(mesh, 128);
}

// A hole on top of a cusp. The flat lid made of rim vertices alone meets the
// surface at a sharp crease. The patch now gets interior vertices placed so
// that it continues the bump; nothing outside the hole moves.
void test_patch_follows_curved_surface() {
    const TriangleSoup soup = make_bump_hole(BumpHole{});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT(report.vertices_added > 0);
    double bend = 0;
    expect_fills_bump(BumpHole{}, 25, bend);
}

// A hole on the side of the cusp, where the lid also tilts against the slope.
void test_patch_on_slope_follows_surface() {
    BumpHole hole;
    hole.hole_x = 1.0;
    hole.radius = 0.9;
    double bend = 0;
    expect_fills_bump(hole, 33, bend);
}

// One rim vertex sticks up. The flat lid ran long triangles up to it and
// folded sharply inside the patch, a spike (126 degrees here). The faces
// around that vertex already bend by about 100 degrees, so the patch cannot
// do much better than that.
void test_patch_under_raised_rim_vertex() {
    BumpHole hole;
    hole.height = 0;
    hole.radius = 0.9;
    hole.raise = 0.75;
    double bend = 0;
    expect_fills_bump(hole, 115, bend);
}

// A flat hole keeps its flat lid: no vertex is added and the faces are the
// same as before this change.
void test_flat_hole_keeps_its_lid() {
    BumpHole hole;
    hole.height = 0;
    const TriangleSoup soup = make_bump_hole(hole);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.vertices_added, 0);
    EXPECT(mesh.to_soup().vertices == soup.vertices);
}

// Many bumps, holes and seeds: every hole closes with a clean patch, the
// surface around it is unchanged, no patch folds sharply, and on average the
// patches bend much less than the flat lids did (50 degrees on average,
// 115 at worst, for these 36 holes).
void test_curved_patches_stay_smooth() {
    double total = 0;
    int cases = 0;
    for (const double height : {1.0, 1.5, 2.5}) {
        for (const double hole_x : {0.0, 0.8}) {
            for (const double radius : {0.8, 1.3}) {
                for (std::uint64_t seed = 1; seed <= 3; ++seed) {
                    BumpHole hole;
                    hole.height = height;
                    hole.hole_x = hole_x;
                    hole.radius = radius;
                    hole.seed = seed;
                    double bend = 0;
                    expect_fills_bump(hole, 90, bend);
                    total += bend;
                    ++cases;
                }
            }
        }
    }
    EXPECT_EQ(cases, 36);
    const double mean = total / cases;
    if (!(mean < 35)) {
        std::cerr << "curved patches bend " << mean << " degrees on average, limit 35\n";
        ++g_failures;
    }
}

// --- Rim flaps and slivers --------------------------------------------------

// A hole edge a -> b as the face beside it holds it, the one nearest the
// point (x, y) among the edges of the hole around (hole_x, 0).
std::array<int, 3> hole_edge_near(const TriangleSoup& soup, double hole_x, double radius, double x, double y) {
    std::vector<std::pair<std::uint64_t, std::array<int, 3>>> halfedges;
    for (const std::array<int, 3>& face : soup.faces) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int a = face[corner];
            const int b = face[(corner + 1) % 3];
            const int lo = std::min(a, b);
            const int hi = std::max(a, b);
            halfedges.push_back({(static_cast<std::uint64_t>(static_cast<std::uint32_t>(lo)) << 32) |
                                     static_cast<std::uint32_t>(hi),
                                 {a, b, face[(corner + 2) % 3]}});
        }
    }
    std::sort(halfedges.begin(), halfedges.end(),
              [](const auto& left, const auto& right) { return left.first < right.first; });
    std::array<int, 3> best{-1, -1, -1};
    double best_distance = 1e9;
    for (std::size_t index = 0; index < halfedges.size(); ++index) {
        const bool single = (index == 0 || halfedges[index - 1].first != halfedges[index].first) &&
                            (index + 1 == halfedges.size() || halfedges[index + 1].first != halfedges[index].first);
        if (!single) {
            continue;
        }
        const std::array<int, 3>& edge = halfedges[index].second;
        const Vec3& a = soup.vertices[static_cast<std::size_t>(edge[0])];
        const Vec3& b = soup.vertices[static_cast<std::size_t>(edge[1])];
        const double mx = (a.x + b.x) / 2;
        const double my = (a.y + b.y) / 2;
        if (std::hypot(mx - hole_x, my) > radius + 0.5) {
            continue;  // the outer boundary
        }
        const double distance = std::hypot(mx - x, my - y);
        if (distance < best_distance) {
            best_distance = distance;
            best = edge;
        }
    }
    return best;  // a, b and the third corner of the face that holds a -> b
}

// Stand a flap of two triangles on the hole edge nearest (x, y): a strip one
// edge long and `height` wide, turned `degrees` away from continuing the
// surface into the hole (90 stands upright, 180 lies back on the surface).
TriangleSoup add_rim_flap(TriangleSoup soup, const BumpHole& hole, double x, double y, double degrees,
                          double height) {
    const std::array<int, 3> edge = hole_edge_near(soup, hole.hole_x, hole.radius, x, y);
    const DPoint a = point_of(soup, edge[0]);
    const DPoint b = point_of(soup, edge[1]);
    const DPoint c = point_of(soup, edge[2]);
    const DPoint along = minus(b, a);
    DPoint up = cross_of(along, minus(c, a));  // the face's normal
    up = DPoint{up.x / norm_of(up), up.y / norm_of(up), up.z / norm_of(up)};
    DPoint into = cross_of(up, along);  // away from c, into the hole
    if (dot_of(into, minus(c, a)) > 0) {
        into = DPoint{-into.x, -into.y, -into.z};
    }
    into = DPoint{into.x / norm_of(into), into.y / norm_of(into), into.z / norm_of(into)};
    const double angle = degrees * 3.14159265358979323846 / 180.0;
    const DPoint lean{height * (into.x * std::cos(angle) + up.x * std::sin(angle)),
                      height * (into.y * std::cos(angle) + up.y * std::sin(angle)),
                      height * (into.z * std::cos(angle) + up.z * std::sin(angle))};
    const int p = static_cast<int>(soup.vertices.size());
    soup.vertices.push_back(Vec3{static_cast<float>(a.x + lean.x), static_cast<float>(a.y + lean.y),
                                 static_cast<float>(a.z + lean.z)});
    soup.vertices.push_back(Vec3{static_cast<float>(b.x + lean.x), static_cast<float>(b.y + lean.y),
                                 static_cast<float>(b.z + lean.z)});
    soup.faces.push_back({edge[1], edge[0], p});
    soup.faces.push_back({edge[1], p, p + 1});
    return soup;
}

// A lip of faces folded back over the surface along `edges` hole edges
// from the one nearest (x, y): `degrees` as for add_rim_flap (165 lies
// nearly flat on the surface outside the hole). Its two ends taper to the
// rim, so no corner of it is free. Many faces in one piece: no flap.
TriangleSoup add_rim_lip(TriangleSoup soup, const BumpHole& hole, double x, double y, int edges, double degrees,
                         double height) {
    std::map<int, int> next;
    {
        std::set<std::pair<int, int>> halfedges;
        for (const std::array<int, 3>& face : soup.faces) {
            for (std::size_t corner = 0; corner < 3; ++corner) {
                halfedges.insert({face[corner], face[(corner + 1) % 3]});
            }
        }
        for (const std::pair<int, int>& edge : halfedges) {
            if (halfedges.count({edge.second, edge.first}) == 0) {
                next[edge.first] = edge.second;
            }
        }
    }
    const std::array<int, 3> first = hole_edge_near(soup, hole.hole_x, hole.radius, x, y);
    std::vector<int> chain{first[0]};
    for (int step = 0; step < edges; ++step) {
        chain.push_back(next.at(chain.back()));
    }
    const double angle = degrees * 3.14159265358979323846 / 180.0;
    std::vector<int> lifted(chain.size(), -1);
    for (std::size_t index = 1; index + 1 < chain.size(); ++index) {
        const DPoint p = point_of(soup, chain[index]);
        DPoint into{hole.hole_x - p.x, -p.y, 0};
        into = DPoint{into.x / norm_of(into), into.y / norm_of(into), 0};
        lifted[index] = static_cast<int>(soup.vertices.size());
        soup.vertices.push_back(Vec3{static_cast<float>(p.x + height * into.x * std::cos(angle)),
                                     static_cast<float>(p.y + height * into.y * std::cos(angle)),
                                     static_cast<float>(p.z + height * std::sin(angle))});
    }
    for (std::size_t index = 0; index + 1 < chain.size(); ++index) {
        const int a = chain[index];
        const int b = chain[index + 1];
        if (lifted[index] >= 0) {
            soup.faces.push_back({b, a, lifted[index]});
        }
        if (lifted[index + 1] >= 0) {
            soup.faces.push_back({b, lifted[index] >= 0 ? lifted[index] : a, lifted[index + 1]});
        }
    }
    return soup;
}

// The rim of a flat hole folds back on one side: a lip of faces lies over
// the surface beside the hole. It is too large to be a flap and has no free
// corner, so before, the patch met it at a fold of about 165 degrees. Now
// the faces along the fold go with the hole, the larger hole closes flat,
// and the report says how many faces went.
void test_folded_rim_is_trimmed() {
    BumpHole hole;
    hole.height = 0;
    const TriangleSoup base = make_bump_hole(hole);
    const TriangleSoup soup = add_rim_lip(base, hole, 1.0, 0.0, 6, 165, 0.25);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.rim_flaps_removed, 0);
    EXPECT_EQ(report.rim_folds_removed, 1);
    EXPECT(report.rim_fold_faces_removed > 10 && report.rim_fold_faces_removed <= 64);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const TriangleSoup after = mesh.to_soup();
    EXPECT_EQ(static_cast<int>(after.faces.size()),
              static_cast<int>(soup.faces.size()) - report.rim_spike_faces_removed - report.rim_fold_faces_removed +
                  report.faces_added);
    expect_consistent_orientation(after);
    expect_clean_patch(after, report.faces_added);
    const double bend = patch_bend_degrees(after, report.faces_added);
    if (!(bend < 30)) {
        std::cerr << "flat hole without its folded lip: patch bends " << bend << " degrees\n";
        ++g_failures;
    }
    EXPECT_EQ(static_cast<int>(report.hole_diagnoses.size()), 1);
    if (report.hole_diagnoses.size() == 1) {
        const meshready::HoleDiagnosis& info = report.hole_diagnoses[0];
        EXPECT(info.result == "trimmed");
        EXPECT(info.fold_note == "used");
        EXPECT_EQ(info.fold_faces, report.rim_fold_faces_removed);
        EXPECT(info.folded_bend >= 0 && info.folded_bend < 30);
    }
    expect_idempotent(mesh, 128);
}

// Without a fold nothing is trimmed, and the diagnosis says none was found.
// (Such a lip may still go as flaps; that is not checked here.)
void test_unfolded_rim_is_not_trimmed() {
    for (const double degrees : {40.0, 100.0}) {
        BumpHole hole;
        hole.height = 0;
        const TriangleSoup soup = add_rim_lip(make_bump_hole(hole), hole, 1.0, 0.0, 6, degrees, 0.25);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(report.holes_filled, 1);
        EXPECT_EQ(report.rim_folds_removed, 0);
        EXPECT_EQ(report.rim_fold_faces_removed, 0);
        EXPECT_EQ(static_cast<int>(report.hole_diagnoses.size()), 1);
        if (report.hole_diagnoses.size() == 1) {
            EXPECT(report.hole_diagnoses[0].fold_note == "none found");
            EXPECT(report.hole_diagnoses[0].result != "trimmed");
        }
    }
}

// A flat sheet with a pleat: along x = 0 it folds back for `width`, then
// forward again `gap` higher, so three layers lie on each other there,
// with folds of nearly 180 degrees. A round hole of `radius` around
// (hole_x, 0.1) is cut in the sheet before it is folded. 32 x 32 cells of
// 0.25, inner vertices moved by up to a fifth of a cell.
TriangleSoup make_pleat_hole(double width, double gap, double hole_x, double radius, std::uint64_t seed) {
    constexpr int kCells = 32;
    constexpr double kCell = 0.25;
    constexpr double kHalf = kCells * kCell / 2;
    TriangleSoup soup;
    std::vector<std::pair<double, double>> plane;
    for (int j = 0; j <= kCells; ++j) {
        for (int i = 0; i <= kCells; ++i) {
            const bool inner = i > 0 && i < kCells && j > 0 && j < kCells;
            const double u = -kHalf + i * kCell + (inner ? 0.2 * kCell * hashed_unit(seed, i, j, 0) : 0.0);
            const double v = -kHalf + j * kCell + (inner ? 0.2 * kCell * hashed_unit(seed, i, j, 1) : 0.0);
            double x = u;
            double z = 0;
            if (u >= width) {
                x = u - 2 * width;
                z = gap;
            } else if (u >= 0) {
                x = -u;
                z = gap * u / width;
            }
            plane.push_back({-kHalf + i * kCell, -kHalf + j * kCell});
            soup.vertices.push_back(Vec3{static_cast<float>(x), static_cast<float>(v), static_cast<float>(z)});
        }
    }
    const auto index_of = [](int i, int j) { return j * (kCells + 1) + i; };
    for (int j = 0; j < kCells; ++j) {
        for (int i = 0; i < kCells; ++i) {
            const int a = index_of(i, j);
            const int b = index_of(i + 1, j);
            const int c = index_of(i + 1, j + 1);
            const int d = index_of(i, j + 1);
            const std::array<std::array<int, 3>, 2> cell =
                (i + j) % 2 != 0 ? std::array<std::array<int, 3>, 2>{{{a, b, c}, {a, c, d}}}
                                 : std::array<std::array<int, 3>, 2>{{{a, b, d}, {b, c, d}}};
            for (const std::array<int, 3>& face : cell) {
                double cu = 0;
                double cv = 0;
                for (const int vertex : face) {
                    cu += plane[static_cast<std::size_t>(vertex)].first / 3;
                    cv += plane[static_cast<std::size_t>(vertex)].second / 3;
                }
                if (std::hypot(cu - hole_x, cv - 0.1) >= radius) {
                    soup.faces.push_back(face);
                }
            }
        }
    }
    return soup;
}

// A hole beside a pleat. The faces along the folds touch the rim only at a
// corner here, so taking them off pinched the boundary there and nothing
// was trimmed: the lid bent 180 degrees. Now the faces at the pinch go too,
// one loop is left, and the patch bends far less.
void test_pinched_fold_is_closed_up() {
    for (std::uint64_t seed = 0; seed < 4; ++seed) {
        const TriangleSoup soup = make_pleat_hole(0.5, 0.1, -0.75, 0.9, seed);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(report.holes_filled, 1);
        EXPECT_EQ(report.rim_folds_removed, 1);
        EXPECT(report.rim_fold_faces_removed > 0 && report.rim_fold_faces_removed <= 64);
        EXPECT_EQ(mesh.boundary_loop_count(), 1);
        EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
        const TriangleSoup after = mesh.to_soup();
        EXPECT_EQ(static_cast<int>(after.faces.size()),
                  static_cast<int>(soup.faces.size()) - report.rim_spike_faces_removed -
                      report.rim_flap_faces_removed - report.rim_fold_faces_removed + report.faces_added);
        expect_consistent_orientation(after);
        expect_clean_patch(after, report.faces_added);
        const double bend = patch_bend_degrees(after, report.faces_added);
        if (!(bend <= 135)) {
            std::cerr << "pleat seed " << seed << ": trimmed patch bends " << bend << " degrees\n";
            ++g_failures;
        }
        EXPECT_EQ(static_cast<int>(report.hole_diagnoses.size()), 1);
        if (report.hole_diagnoses.size() == 1) {
            EXPECT(report.hole_diagnoses[0].result == "trimmed");
            EXPECT(report.hole_diagnoses[0].fold_note == "used");
            EXPECT(report.hole_diagnoses[0].lid_bend > 170);
        }
    }
}

// A flap of two faces stands up on the rim of a hole in a flat surface.
// A rim spike is one face with a free corner, so this was not one, and the
// patch had to meet it at a sharp bend. Now the flap goes and the hole is
// closed flat.
void test_rim_flap_is_taken_off() {
    BumpHole hole;
    hole.height = 0;
    const TriangleSoup base = make_bump_hole(hole);
    const TriangleSoup soup = add_rim_flap(base, hole, 1.0, 0.0, 110, 0.25);
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT_EQ(report.rim_flaps_removed, 1);
    EXPECT_EQ(report.rim_flap_faces_removed, 2);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
    const TriangleSoup after = mesh.to_soup();
    // Everything but the flap is kept; the flap's own two corners go.
    EXPECT(keeps_all_faces(base, after));
    EXPECT_EQ(static_cast<int>(after.faces.size()), static_cast<int>(soup.faces.size()) - 2 + report.faces_added);
    expect_consistent_orientation(after);
    expect_clean_patch(after, report.faces_added);
    const double bend = patch_bend_degrees(after, report.faces_added);
    if (!(bend < 10)) {
        std::cerr << "flat hole without its flap: patch bends " << bend << " degrees\n";
        ++g_failures;
    }
    expect_idempotent(mesh, 128);
}

// The same on a cusp, flaps at several angles. Upright and leaning back
// they go; one that just continues the surface (40 degrees) stays.
void test_rim_flaps_on_curved_surface() {
    for (const double degrees : {40.0, 100.0, 150.0}) {
        const BumpHole hole;
        const TriangleSoup base = make_bump_hole(hole);
        const TriangleSoup soup = add_rim_flap(base, hole, 1.0, 0.0, degrees, 0.25);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(report.holes_filled, 1);
        const int expected = degrees > 90 ? 2 : 0;
        EXPECT_EQ(report.rim_spike_faces_removed + report.rim_flap_faces_removed, expected);
        const TriangleSoup after = mesh.to_soup();
        EXPECT(keeps_all_faces(base, after));
        EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
        expect_consistent_orientation(after);
        if (expected > 0) {
            expect_clean_patch(after, report.faces_added);
            const double bend = patch_bend_degrees(after, report.faces_added);
            if (!(bend < 30)) {
                std::cerr << "cusp without a " << degrees << " degree flap: patch bends " << bend << " degrees\n";
                ++g_failures;
            }
        }
    }
}

// A sliver on the rim: a face far too thin to see, folded back, whose normal
// points anywhere. It is too thin to be taken off as a spike, and the
// smooth patch used to be measured against it and given up for the flat lid.
// Slivers are now left out of that measure.
void test_rim_sliver_does_not_block_smooth_patch() {
    const BumpHole hole;
    TriangleSoup soup = make_bump_hole(hole);
    const std::array<int, 3> edge = hole_edge_near(soup, hole.hole_x, hole.radius, 1.0, 0.0);
    const DPoint a = point_of(soup, edge[0]);
    const DPoint b = point_of(soup, edge[1]);
    const DPoint c = point_of(soup, edge[2]);
    // Tip 1/10000 of the edge length off its middle, towards the face that
    // holds the edge: the sliver lies folded over that face.
    const DPoint middle{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    const DPoint towards = minus(c, middle);
    const double step = 1e-4 * norm_of(minus(b, a)) / norm_of(towards);
    soup.vertices.push_back(Vec3{static_cast<float>(middle.x + step * towards.x),
                                 static_cast<float>(middle.y + step * towards.y),
                                 static_cast<float>(middle.z + step * towards.z)});
    soup.faces.push_back({edge[1], edge[0], static_cast<int>(soup.vertices.size()) - 1});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    const RepairReport report = meshready::fill_small_holes(mesh, 128);
    EXPECT_EQ(report.holes_filled, 1);
    EXPECT_EQ(report.rim_spike_faces_removed, 0);
    EXPECT(report.vertices_added > 0);
    const TriangleSoup after = mesh.to_soup();
    EXPECT(keeps_all_faces(soup, after));
    EXPECT(keeps_old_vertices(soup, after));
    EXPECT_EQ(mesh.non_manifold_edge_count(), 0);
}

// --- Hole diagnosis ---------------------------------------------------------

// The report says, per hole, which patch was used and why the others were
// not. It changes nothing in the repair.
void test_hole_diagnosis_explains_each_hole() {
    {
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_bump_hole(BumpHole{}), false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        EXPECT_EQ(static_cast<int>(report.hole_diagnoses.size()), 1);
        const meshready::HoleDiagnosis& item = report.hole_diagnoses.front();
        EXPECT(item.result == "smooth");
        EXPECT(item.smooth_note == "used");
        EXPECT_EQ(item.faces_added, report.faces_added);
        EXPECT_EQ(item.vertices_added, report.vertices_added);
        EXPECT(item.lid_bend > 35 && item.smooth_bend < 25);
        EXPECT(std::abs(item.center[0]) < 0.2 && std::abs(item.center[1]) < 0.2);
        EXPECT(item.flap_note == "none found");
    }
    {
        BumpHole hole;
        hole.height = 0;
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_bump_hole(hole), false);
        const RepairReport report = meshready::fill_small_holes(mesh, 128);
        const meshready::HoleDiagnosis& item = report.hole_diagnoses.front();
        EXPECT(item.result == "lid");
        EXPECT(item.smooth_note == "not smoother");
        EXPECT_EQ(item.fold_edges, 0);
    }
    {
        BumpHole hole;
        hole.height = 0;
        const TriangleSoup soup = add_rim_flap(make_bump_hole(hole), hole, 1.0, 0.0, 110, 0.25);
        HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
        meshready::StatsReport stats;
        stats.input_format = "ply_binary_little_endian";
        stats.output_format = "ply_binary_little_endian";
        stats.fill_holes_applied = true;
        stats.fill_holes = meshready::fill_small_holes(mesh, 128);
        stats.stats = mesh.stats();
        const meshready::HoleDiagnosis& item = stats.fill_holes.hole_diagnoses.front();
        EXPECT(item.result == "opened");
        EXPECT(item.flap_note == "used");
        EXPECT_EQ(item.flaps_found, 1);
        EXPECT(item.fold_edges >= 1 && item.max_fold > 100);
        EXPECT(!item.pieces.empty() && item.pieces.front() == 2);
        const std::string text = meshready::stats_report_json(stats);
        EXPECT(text.find("\"hole_diagnosis\": [") != std::string::npos);
        EXPECT(text.find("\"result\": \"opened\"") != std::string::npos);
        EXPECT(text.find("\"flap_note\": \"used\"") != std::string::npos);
    }
}

int main() {
    test_open_cube_hole_closes();
    test_threshold_keeps_a_larger_hole();
    test_grid_keeps_the_outer_boundary();
    test_oversized_interior_hole_stays_open();
    test_orientation_of_a_single_triangle_cap();
    test_nonmanifold_loops_are_skipped();
    test_two_open_triangles_are_kept();
    test_collinear_hole_is_skipped();
    test_single_outer_boundary_is_not_filled();
    test_loop_too_long_to_triangulate_is_skipped();
    test_closed_mesh_and_degenerate_count();
    test_filled_faces_round_trip_as_added();
    test_large_mesh_hole_filling();
    test_report_json();
    test_report_json_with_removal();
    test_large_boundary_loop_fills();
    test_hole_with_rim_spike_fills();
    test_rim_spike_kept_outside_filled_holes();
    test_hole_with_long_spike_chain_fills();
    test_added_face_flags_after_spike_removal();
    test_added_face_flags_edge_cases();
    test_healthy_rim_faces_are_kept();
    test_spike_fold_threshold();
    test_folded_component_is_never_used_up();
    test_skipped_hole_keeps_its_spikes();
    test_failed_insertion_restores_spikes();
    test_hole_with_more_edges_than_the_rim();
    test_lone_loop_is_judged_by_its_opening();
    test_closed_piece_with_several_holes_closes();
    test_lone_hole_with_spike_closes();
    test_broken_outer_boundary();
    test_multiple_open_pieces();
    test_fill_outer_boundaries_option();
    test_twisted_loop_on_thin_crest_fills();
    test_twisted_loops_close_cleanly();
    test_twisted_loop_blocked_by_other_face_stays_open();
    test_curled_edge_strip_is_removed();
    test_wide_edge_strip_is_kept();
    test_edge_strip_in_report_json();
    test_patch_follows_curved_surface();
    test_patch_on_slope_follows_surface();
    test_patch_under_raised_rim_vertex();
    test_flat_hole_keeps_its_lid();
    test_curved_patches_stay_smooth();
    test_rim_flap_is_taken_off();
    test_folded_rim_is_trimmed();
    test_unfolded_rim_is_not_trimmed();
    test_pinched_fold_is_closed_up();
    test_rim_flaps_on_curved_surface();
    test_rim_sliver_does_not_block_smooth_patch();
    test_hole_diagnosis_explains_each_hole();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
