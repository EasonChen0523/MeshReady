#pragma once

#include "meshready/types.hpp"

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
    // Faces with a repeated vertex index are skipped.
    static HalfedgeMesh from_soup(const TriangleSoup& soup, bool weld_exact_positions);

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
    std::vector<NonManifoldEdge> non_manifold_edges() const;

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
    void validate() const;

    std::vector<Vertex> vertices_;
    std::vector<Halfedge> halfedges_;
    std::vector<Face> faces_;
    std::vector<Edge> edges_;
    int skipped_degenerate_faces_ = 0;
};

}  // namespace meshready
