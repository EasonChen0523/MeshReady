// Duplicate-point clustering against a pairwise reference, and the check of
// epsilon against the size of the mesh.

#include "check.hpp"
#include "meshready/repair.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using meshready::EpsilonCheck;
using meshready::HalfedgeMesh;
using meshready::TriangleSoup;
using meshready::Vec3;

// Lowest-index member of every epsilon cluster, found by comparing all pairs.
std::vector<Vec3> reference_weld(const std::vector<Vec3>& points, double epsilon) {
    std::vector<std::size_t> label(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        label[i] = i;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t i = 0; i < points.size(); ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                const double x = (points[i].x - points[j].x) / epsilon;
                const double y = (points[i].y - points[j].y) / epsilon;
                const double z = (points[i].z - points[j].z) / epsilon;
                if (label[i] != label[j] && x * x + y * y + z * z <= 1) {
                    label[i] = label[j] = std::min(label[i], label[j]);
                    changed = true;
                }
            }
        }
    }
    std::vector<Vec3> kept;
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (label[i] == i) {
            kept.push_back(points[i]);
        }
    }
    return kept;
}

void test_matches_pairwise_reference() {
    std::mt19937 random(7);
    // The last center is so large next to epsilon that the grid has to widen
    // its cells; the doubles there are about 1/8 epsilon apart.
    for (const double center : {0.0, -3.0, 1e4, 1e9}) {
        const double epsilon = center == 1e9 ? 1e-6 : 1e-4;
        // From mostly separate points to nearly everything in one cluster.
        for (const double spread : {12.0, 6.0, 3.0, 1.0}) {
            std::uniform_real_distribution<double> offset(-spread * epsilon, spread * epsilon);
            TriangleSoup soup;
            for (int index = 0; index < 250; ++index) {
                soup.vertices.push_back(
                    {center + offset(random), center + offset(random), center + offset(random)});
                if (index % 5 == 0) {
                    soup.vertices.push_back(soup.vertices[soup.vertices.size() / 2]);
                }
            }
            HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
            const std::vector<Vec3> expected = reference_weld(soup.vertices, epsilon);
            const auto diagnosis = meshready::diagnose_duplicate_points(mesh, epsilon);
            const int merged = static_cast<int>(soup.vertices.size() - expected.size());
            EXPECT_EQ(diagnosis.exact_duplicate_vertices + diagnosis.near_duplicate_vertices, merged);
            EXPECT_EQ(meshready::weld_duplicate_points(mesh, epsilon).vertices_merged, merged);
            EXPECT(mesh.to_soup().vertices == expected);
        }
    }
}

TriangleSoup make_flat_grid(int side, double spacing) {
    TriangleSoup soup;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            soup.vertices.push_back({x * spacing, y * spacing, 0});
            if (x + 1 < side && y + 1 < side) {
                const int a = y * side + x;
                soup.faces.push_back({a, a + 1, a + side + 1});
                soup.faces.push_back({a, a + side + 1, a + side});
            }
        }
    }
    return soup;
}

void test_grid_in_metres() {
    // 0.05 mm spacing stored in metres. The default epsilon is twice that and
    // used to weld the whole grid to 1 vertex and 0 faces.
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_flat_grid(41, 5e-5), false);
    const auto before = mesh.stats();
    const auto diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT(std::abs(diagnosis.median_edge_length - 5e-5) < 1e-12);
    EXPECT(diagnosis.epsilon_check == EpsilonCheck::TooLarge);
    std::string message;
    try {
        (void)meshready::weld_duplicate_points(mesh);
    } catch (const std::invalid_argument& error) {
        message = error.what();
    }
    EXPECT(message.find("too large for this mesh") != std::string::npos);
    EXPECT(message.find("at most 5e-06") != std::string::npos);
    EXPECT(mesh.stats() == before);
    // The suggested epsilon and an exact weld both work, and change nothing.
    for (const double epsilon : {5e-6, 0.0}) {
        EXPECT_EQ(meshready::weld_duplicate_points(mesh, epsilon).vertices_merged, 0);
        EXPECT(meshready::diagnose_duplicate_points(mesh, epsilon).epsilon_check ==
               EpsilonCheck::Ok);
    }
    EXPECT(mesh.stats() == before);

    // The same grid in millimetres is fine with the default.
    HalfedgeMesh millimetres = HalfedgeMesh::from_soup(make_flat_grid(41, 0.05), false);
    EXPECT(meshready::diagnose_duplicate_points(millimetres).epsilon_check == EpsilonCheck::Ok);
    EXPECT_EQ(meshready::weld_duplicate_points(millimetres).vertices_merged, 0);
    EXPECT(millimetres.stats() == before);
}

void test_epsilon_limits() {
    EXPECT(meshready::check_duplicate_epsilon(0.1, 1) == EpsilonCheck::Ok);
    EXPECT(meshready::check_duplicate_epsilon(0.11, 1) == EpsilonCheck::Large);
    EXPECT(meshready::check_duplicate_epsilon(0.5, 1) == EpsilonCheck::Large);
    EXPECT(meshready::check_duplicate_epsilon(0.51, 1) == EpsilonCheck::TooLarge);
    EXPECT(meshready::check_duplicate_epsilon(0, 1) == EpsilonCheck::Ok);
    EXPECT(meshready::check_duplicate_epsilon(5, 0) == EpsilonCheck::Ok);

    // Large is only a warning: the weld still runs.
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(make_flat_grid(5, 1), false);
    EXPECT_EQ(meshready::weld_duplicate_points(mesh, 0.4).vertices_merged, 0);

    // Without faces there is no edge length to compare with.
    TriangleSoup cloud;
    cloud.vertices = {{0, 0, 0}, {1, 0, 0}, {9, 0, 0}};
    HalfedgeMesh points = HalfedgeMesh::from_soup(cloud, false);
    const auto diagnosis = meshready::diagnose_duplicate_points(points, 2);
    EXPECT(diagnosis.median_edge_length == 0);
    EXPECT(diagnosis.epsilon_check == EpsilonCheck::Ok);
    EXPECT_EQ(meshready::weld_duplicate_points(points, 2).vertices_merged, 1);

    // Zero-length edges do not pull the median down, even when they are most
    // of the edges.
    TriangleSoup needles;
    needles.vertices = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {1, 0, 0}};
    needles.faces = {{0, 1, 2}, {0, 1, 2}, {0, 1, 3}};
    EXPECT(meshready::diagnose_duplicate_points(HalfedgeMesh::from_soup(needles, false))
               .median_edge_length == 1);
}

}  // namespace

int main() {
    test_matches_pairwise_reference();
    test_grid_in_metres();
    test_epsilon_limits();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
