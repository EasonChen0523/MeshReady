#pragma once

#include "meshready/halfedge_mesh.hpp"

#include <array>
#include <vector>

// Internal to the repair pass; exposed only so the tests can exercise the
// rollback with a patch that cannot be inserted.
namespace meshready {
namespace detail {

// Everything fill_small_holes wants to do to one hole, in the vertex and face
// indices of the mesh before the pass.
struct HolePatch {
    std::vector<std::array<int, 3>> triangles;
    // Folded rim spikes to delete first. No other patch uses their tips.
    std::vector<int> spike_faces;
    // How many of the faces at the end of spike_faces are rim flaps, and in
    // how many flaps.
    int flap_faces = 0;
    int flaps = 0;
    // Faces along a fold of the rim at the end of spike_faces (not together
    // with flaps).
    int fold_faces = 0;
    // New interior vertices. A corner index n + k, where n is the vertex
    // count of the mesh before the pass, is new_vertices[k].
    std::vector<Vec3> new_vertices;
};

// Apply each patch completely or not at all: a hole's spike faces are deleted
// only if all of its triangles can be inserted, and otherwise stay exactly as
// they were. Returns one entry per patch, true when it was applied. Existing
// faces keep their order, and new faces follow them in patch order. Vertices
// that only deleted spikes used are dropped.
std::vector<bool> apply_hole_patches(HalfedgeMesh& mesh, const std::vector<HolePatch>& patches);

}  // namespace detail
}  // namespace meshready
