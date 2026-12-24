// Many vertices within one epsilon. The results are simple; what matters is
// that this finishes. CTest stops it after a time limit that a pairwise
// comparison exceeds many times over.

#include "check.hpp"
#include "meshready/repair.hpp"

#include <cstddef>
#include <random>

int main() {
    using meshready::HalfedgeMesh;
    constexpr int kCount = 200000;
    const double epsilon = meshready::kDefaultDuplicateEpsilon;

    // Every vertex at one position.
    meshready::TriangleSoup soup;
    soup.vertices.assign(kCount, {1, 2, 3});
    HalfedgeMesh mesh = HalfedgeMesh::from_soup(soup, false);
    auto diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(diagnosis.exact_duplicate_groups, 1);
    EXPECT_EQ(diagnosis.exact_duplicate_vertices, kCount - 1);
    EXPECT_EQ(diagnosis.near_duplicate_groups, 0);
    EXPECT_EQ(diagnosis.near_duplicate_vertices, 0);
    EXPECT_EQ(meshready::weld_duplicate_points(mesh).vertices_merged, kCount - 1);

    // Distinct positions in two boxes, each smaller than epsilon and farther
    // than epsilon from the other. No exact duplicates to collapse here.
    std::mt19937 random(3);
    std::uniform_real_distribution<double> offset(0, 0.5 * epsilon);
    for (int index = 0; index < kCount; ++index) {
        const double box = index % 2 == 0 ? 0 : 1.6 * epsilon;
        soup.vertices[static_cast<std::size_t>(index)] = {box + offset(random), offset(random),
                                                          offset(random)};
    }
    mesh = HalfedgeMesh::from_soup(soup, false);
    diagnosis = meshready::diagnose_duplicate_points(mesh);
    EXPECT_EQ(diagnosis.exact_duplicate_vertices, 0);
    EXPECT_EQ(diagnosis.near_duplicate_groups, 2);
    EXPECT_EQ(diagnosis.near_duplicate_vertices, kCount - 2);
    EXPECT_EQ(meshready::weld_duplicate_points(mesh).vertices_merged, kCount - 2);

    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
