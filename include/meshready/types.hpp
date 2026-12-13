#pragma once

#include <array>
#include <string>
#include <vector>

namespace meshready {

struct Vec3 {
    double x = 0;
    double y = 0;
    double z = 0;
};

inline bool operator==(const Vec3& a, const Vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

inline bool operator!=(const Vec3& a, const Vec3& b) { return !(a == b); }

// Indexed triangle soup. STL import duplicates a vertex per corner; PLY import
// keeps the file's vertex indices. HalfedgeMesh::from_soup welds STL vertices.
//
// face_added is a file annotation, not topology. It is empty when the mesh has
// no per-face `added` property. When set, it has one value per face: 0 means
// the face was already in the mesh, and any other value (normally 1) means the
// face was appended by repair. The half-edge mesh does not store these flags;
// to_soup() leaves the vector empty.
struct TriangleSoup {
    std::vector<Vec3> vertices;
    std::vector<std::array<int, 3>> faces;
    std::vector<unsigned char> face_added;
};

// Topology counts reported by the CLI and the JSON stats report.
// boundary_edges counts undirected edges used by exactly one triangle
// (the red open edges in the viewer); boundary_loops counts the closed
// walks those edges form when they close.
struct MeshStats {
    int vertices = 0;
    int faces = 0;
    int edges = 0;
    int boundary_loops = 0;
    int components = 0;
    int non_manifold_edges = 0;
    int boundary_edges = 0;
};

inline bool operator==(const MeshStats& a, const MeshStats& b) {
    return a.vertices == b.vertices && a.faces == b.faces && a.edges == b.edges &&
           a.boundary_loops == b.boundary_loops && a.components == b.components &&
           a.non_manifold_edges == b.non_manifold_edges &&
           a.boundary_edges == b.boundary_edges;
}

// A mesh is a closed shell when it has faces, no boundary loops and no
// non-manifold edges. An intraoral scan is an open surface, so "not a
// closed shell" is the expected state there, not by itself a defect: the
// largest true boundary is deliberately preserved by hole filling.
inline bool is_closed_shell(const MeshStats& stats) {
    return stats.faces > 0 && stats.boundary_loops == 0 && stats.non_manifold_edges == 0;
}

inline bool operator!=(const MeshStats& a, const MeshStats& b) { return !(a == b); }

// Undirected edge that is not a manifold interior edge and not a boundary edge.
// v0 < v1. face_count is the number of incident triangles.
struct NonManifoldEdge {
    int v0 = -1;
    int v1 = -1;
    int face_count = 0;
};

// One problem edge as a drawable segment: endpoint positions plus the
// number of incident triangles.
struct EdgeSegment {
    Vec3 a;
    Vec3 b;
    int face_count = 0;
};

// Cap on problem-edge segments handed to the viewer per edge kind
// (boundary, non-manifold). Counts in stats and reports stay exact; only
// the drawn segments stop at this many, so a pathological mesh cannot
// make the viewer allocate unbounded line geometry (200k segments is
// 1.2M floats, about 4.8 MB per kind). The viewer JS uses the same cap
// (MAX_PROBLEM_EDGE_SEGMENTS in viewer/js/parse.js).
inline constexpr int kMaxProblemEdgeSegments = 200000;

enum class MeshFormat {
    StlAscii,
    StlBinary,
    PlyAscii,
    PlyBinaryLittleEndian,
    // Binary little-endian PLY with double (float64) x/y/z vertex
    // coordinates, instead of the float32 coordinates PlyBinaryLittleEndian
    // writes. Reading a binary PLY whose x/y/z properties are all double
    // reports this format.
    PlyBinaryLittleEndianDouble,
};

}  // namespace meshready
