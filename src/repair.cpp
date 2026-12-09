#include "meshready/repair.hpp"

namespace meshready {

RepairReport fill_small_holes([[maybe_unused]] HalfedgeMesh& mesh,
                               [[maybe_unused]] int max_boundary_edges) {
    // TODO(repair): Fill only loops with <= max_boundary_edges edges, always
    // keep the longest boundary, and never force a watertight mesh.
    return {};
}

RepairReport remove_small_components([[maybe_unused]] HalfedgeMesh& mesh,
                                      [[maybe_unused]] int min_faces,
                                      [[maybe_unused]] bool keep_largest) {
    // TODO(repair): Delete components below min_faces, or keep only the
    // largest component when keep_largest is set.
    return {};
}

RepairReport fix_non_manifold([[maybe_unused]] HalfedgeMesh& mesh) {
    // TODO(repair): Split non-manifold edges so each edge has at most two
    // incident faces. Report the edges; do not crash.
    return {};
}

}  // namespace meshready
