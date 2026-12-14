#pragma once

#include "meshready/types.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace meshready {

// Triangle half-edge mesh.
//
// Faces are oriented cycles of three half-edges. An undirected edge is:
//   - boundary, when exactly one triangle uses it
//   - manifold, when exactly two triangles use it in opposite directions
//   - non-manifold, when more than two triangles use it, or two triangles use
//     it in the same direction
//
// Non-manifold edges are recorded and left unpaired. Building a mesh never
// crashes because an edge has more than two incident faces.
//
// A boundary loop is a closed walk of boundary half-edges. From a boundary
// half-edge, the next one is found by rotating around its destination vertex
// across manifold twins until the next boundary half-edge. A chain that cannot
// close (for example because it runs into a non-manifold edge) is not a loop.
//
// A connected component is a maximal set of faces joined by shared edges,
// including non-manifold edges. Faces that meet only at a vertex are separate
// components. Vertex positions are not compared except when weld_exact_positions
// is set, which merges vertices with identical coordinates (STL import).
class HalfedgeMesh {
public:
    HalfedgeMesh() = default;

    // Throws std::invalid_argument if a face index is out of range, a
    // coordinate is not finite, or the mesh does not fit in 32-bit indices.
    // Faces with a repeated vertex index are skipped. skipped_degenerate_faces
    // is added to that count so a rebuild can keep an earlier import's tally.
    static HalfedgeMesh from_soup(const TriangleSoup& soup, bool weld_exact_positions,
                                  int skipped_degenerate_faces = 0);

    MeshStats stats() const;
    TriangleSoup to_soup() const;

    int vertex_count() const { return static_cast<int>(vertices_.size()); }
    int face_count() const { return static_cast<int>(faces_.size()); }
    int edge_count() const { return static_cast<int>(edges_.size()); }
    int boundary_loop_count() const { return static_cast<int>(boundary_loop_lengths().size()); }
    int boundary_edge_count() const;
    int component_count() const;
    int non_manifold_edge_count() const;
    int skipped_degenerate_face_count() const { return skipped_degenerate_faces_; }

    // One entry per closed boundary loop, in discovery order. The value is the
    // number of boundary edges in that loop.
    std::vector<int> boundary_loop_lengths() const;

    // Closed boundary loops in the same discovery order as boundary_loop_lengths.
    // vertices[i] is the origin of one boundary half-edge; the walk continues to
    // vertices[(i + 1) % n]. neighbor_normals[i] is the unit normal of the face
    // beside that directed edge, or zero when the face has no area.
    // nonmanifold_edge is set when a loop vertex is an endpoint of a non-manifold
    // edge. nonmanifold_vertex is set when a loop vertex is repeated, has a
    // boundary degree other than two, or its incident faces form more than one
    // umbrella.
    struct BoundaryLoop {
        std::vector<int> vertices;
        std::vector<Vec3> neighbor_normals;
        double perimeter = 0;
        bool nonmanifold_edge = false;
        bool nonmanifold_vertex = false;
    };
    std::vector<BoundaryLoop> boundary_loops() const;

    // Append one oriented triangle. An edge that already exists must be a
    // single boundary half-edge running in the opposite direction; it becomes
    // the twin. Returns false if a vertex is repeated or out of range, or if
    // any edge is already manifold, non-manifold, or wound the same way.
    // This does not run the full invariant check: callers that append many
    // triangles (hole filling) call validate_invariants() once per batch
    // instead, so appending stays O(1) per edge instead of O(mesh size).
    bool add_triangle(int v0, int v1, int v2);

    // Append a batch of triangles with add_triangle(), all or nothing: if
    // any triangle is rejected, the ones already appended by this call are
    // removed again and the mesh is exactly as it was. Undoing costs
    // O(batch size), not O(mesh size), so a caller filling many holes does
    // not need to copy the whole mesh before each patch.
    bool add_triangles(const std::vector<std::array<int, 3>>& triangles);

    // Check every half-edge invariant, including the edge lookup index.
    // Throws std::logic_error on the first broken invariant. Repair passes
    // call this once per pass (for example at the end of fill_small_holes)
    // rather than after every added triangle.
    void validate_invariants() const { validate(); }

    std::vector<NonManifoldEdge> non_manifold_edges() const;

    // Non-manifold edges as drawable segments, in the same sorted order
    // as non_manifold_edges(), stopping after max_segments entries (the
    // exact total is non_manifold_edge_count()). The viewer draws these
    // pink/magenta, distinct from the red boundary edges. A negative
    // max_segments is treated as zero.
    std::vector<EdgeSegment> non_manifold_edge_segments(
        int max_segments = kMaxProblemEdgeSegments) const;

private:
    struct Vertex {
        double x = 0;
        double y = 0;
        double z = 0;
        int halfedge = -1;
    };

    struct Halfedge {
        int vertex = -1;
        int face = -1;
        int next = -1;
        int prev = -1;
        int twin = -1;
        int edge = -1;
    };

    struct Face {
        int halfedge = -1;
    };

    struct Edge {
        int v0 = -1;
        int v1 = -1;
        int face_count = 0;
        bool non_manifold = false;
        std::vector<int> halfedges;
        std::vector<int> faces;
    };

    int destination(int halfedge) const;
    int next_boundary_halfedge(int halfedge) const;
    bool opposite_halfedges(int a, int b) const;
    Vec3 face_normal_at(int halfedge) const;
    void validate() const;
    // Remove every face appended by add_triangle() after the mesh had
    // face_count faces and edge_count edges.
    void truncate_appended(int face_count, int edge_count);

    std::vector<Vertex> vertices_;
    std::vector<Halfedge> halfedges_;
    std::vector<Face> faces_;
    std::vector<Edge> edges_;
    // Undirected edge key (same edge_key() as from_soup()) to edge index.
    // Built by from_soup() and kept in step by add_triangle(), so appending
    // a triangle finds its edges in O(1) instead of scanning all edges.
    std::unordered_map<std::uint64_t, int> edge_index_;
    int skipped_degenerate_faces_ = 0;
};

}  // namespace meshready
