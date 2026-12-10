#pragma once

#include "meshready/halfedge_mesh.hpp"

#include <string>
#include <vector>

namespace meshready {

// One boundary loop that was not filled.
struct SkippedBoundary {
    int edge_count = 0;
    std::string reason;
};

// Result of one repair pass. Component removal and non-manifold repair still
// leave their counters at zero.
struct RepairReport {
    int max_boundary_edges = 0;
    int boundary_loops_found = 0;
    int holes_filled = 0;
    int holes_skipped = 0;
    int faces_added = 0;
    int vertices_added = 0;
    // True when a largest loop was present and left in the mesh.
    bool largest_boundary_preserved = false;
    std::vector<SkippedBoundary> skipped;

    int components_removed = 0;
    int faces_removed = 0;
    int non_manifold_edges_fixed = 0;
};

// Largest boundary loop accepted for hole filling, in edges. The CLI, the
// viewer, and the WebAssembly entry point all reject larger values, and the
// dynamic program below refuses to triangulate longer loops, so no caller
// can make triangulation run in O(n^3) time on an unbounded n. Loops longer
// than this are reported as "boundary too long to triangulate".
inline constexpr int kMaxBoundaryEdges = 512;

// Fill boundary loops that have at most max_boundary_edges edges.
//
// Closed loops are found with the half-edge walk. The largest loop (most
// edges, then the longer perimeter) is kept whenever the mesh has two or more
// loops, so an open surface is not forced watertight. A lone loop is a hole
// in an otherwise closed surface and is filled when it is small enough,
// unless it is the outer boundary of an already triangulated open surface:
// a lone loop whose fan diagonal already exists as a mesh edge, or whose
// patch cannot be inserted, is skipped as the outer boundary instead of
// being reported as degenerate. Loops that touch a non-manifold edge or
// vertex are skipped.
//
// Each filled loop is reversed to match the winding of the neighboring faces
// and triangulated with a Liepa 2003 style minimum-area / dihedral-weighted
// dynamic program. A fan is used when that program cannot cover the polygon.
//
// TODO(repair): Liepa 2003 also refines new triangles to the surrounding edge
// length and fairs only the new interior vertices. This pass does neither, so
// vertices_added stays 0 and existing vertices are not moved.
//
// Running the fill again adds nothing once every remaining loop is longer
// than max_boundary_edges, or the mesh is closed. If every loop is within the
// threshold and more than one loop exists, the first call keeps the largest
// and a later call sees one in-threshold loop and fills it. Choose a threshold
// below the outer boundary to keep an open surface open across repeated runs.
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
