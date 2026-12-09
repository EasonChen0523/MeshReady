#pragma once

#include "meshready/halfedge_mesh.hpp"

namespace meshready {

// Result of one repair pass. The skeleton stubs leave every counter at zero.
struct RepairReport {
    int holes_filled = 0;
    int faces_added = 0;
    int components_removed = 0;
    int faces_removed = 0;
    int non_manifold_edges_fixed = 0;
};

// Fill boundary loops that have at most max_boundary_edges edges.
//
// TODO(repair): Open surfaces must stay open. When this is implemented:
//   - do not fill the longest boundary loop (keep the largest boundary)
//   - do not add faces only to make the mesh watertight
//   - leave loops longer than max_boundary_edges unchanged
//   - update half-edge connectivity
//   - set holes_filled and faces_added
// Intraoral scans are one example of an open surface this policy is for.
// This stub does not modify the mesh.
RepairReport fill_small_holes(HalfedgeMesh& mesh, int max_boundary_edges);

// Remove small connected components.
//
// TODO(repair): When keep_largest is true, keep only the component with the
// most faces (break ties by the lowest face index) and remove every other
// component. When keep_largest is false, remove each component whose face
// count is strictly less than min_faces. Drop vertices that belonged only to
// removed faces. Set components_removed and faces_removed.
// This stub does not modify the mesh.
RepairReport remove_small_components(HalfedgeMesh& mesh, int min_faces, bool keep_largest);

// Make every edge incident to at most two oppositely oriented faces.
//
// TODO(repair): Split vertices along non-manifold edges (more than two
// incident faces, or two faces wound the same way) so each edge becomes
// manifold or boundary. Do not crash on non-manifold input. Set
// non_manifold_edges_fixed.
// This stub does not modify the mesh.
RepairReport fix_non_manifold(HalfedgeMesh& mesh);

}  // namespace meshready
