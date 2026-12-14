#include "meshready/halfedge_mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace meshready {
namespace {

std::uint64_t double_bits(double value) {
    static_assert(sizeof(double) == sizeof(std::uint64_t), "double must be 64-bit");
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    // -0 and +0 are the same position.
    if (bits == 0x8000000000000000ULL) {
        bits = 0;
    }
    return bits;
}

struct Vec3Hash {
    std::size_t operator()(const Vec3& value) const noexcept {
        std::size_t hash = std::hash<std::uint64_t>{}(double_bits(value.x));
        hash ^= std::hash<std::uint64_t>{}(double_bits(value.y)) + 0x9e3779b97f4a7c15ULL +
                (hash << 6) + (hash >> 2);
        hash ^= std::hash<std::uint64_t>{}(double_bits(value.z)) + 0x9e3779b97f4a7c15ULL +
                (hash << 6) + (hash >> 2);
        return hash;
    }
};

std::uint64_t edge_key(int a, int b) {
    const int lo = std::min(a, b);
    const int hi = std::max(a, b);
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(lo)) << 32) |
           static_cast<std::uint32_t>(hi);
}

[[noreturn]] void invariant(const char* message) {
    throw std::logic_error(std::string("half-edge invariant failed: ") + message);
}

}  // namespace

int HalfedgeMesh::destination(int halfedge) const {
    return halfedges_[static_cast<std::size_t>(halfedges_[static_cast<std::size_t>(halfedge)].next)]
        .vertex;
}

bool HalfedgeMesh::opposite_halfedges(int a, int b) const {
    return halfedges_[static_cast<std::size_t>(a)].vertex == destination(b) &&
           halfedges_[static_cast<std::size_t>(b)].vertex == destination(a);
}

HalfedgeMesh HalfedgeMesh::from_soup(const TriangleSoup& soup, bool weld_exact_positions,
                                     int skipped_degenerate_faces) {
    if (skipped_degenerate_faces < 0) {
        throw std::invalid_argument("negative skipped degenerate face count");
    }
    if (soup.vertices.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        soup.faces.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("mesh exceeds the index range of this build");
    }

    HalfedgeMesh mesh;
    const int source_vertex_count = static_cast<int>(soup.vertices.size());

    auto finite = [](const Vec3& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    };

    std::unordered_map<Vec3, int, Vec3Hash> weld_map;
    if (weld_exact_positions) {
        weld_map.reserve(soup.vertices.size() * 2 + 1);
    } else {
        mesh.vertices_.reserve(soup.vertices.size());
        for (const Vec3& position : soup.vertices) {
            if (!finite(position)) {
                throw std::invalid_argument("non-finite vertex coordinate");
            }
            mesh.vertices_.push_back(Vertex{position.x, position.y, position.z, -1});
        }
    }

    auto map_index = [&](int index, int face_index) {
        if (index < 0 || index >= source_vertex_count) {
            throw std::invalid_argument("face " + std::to_string(face_index) +
                                        " references out-of-range vertex " + std::to_string(index));
        }
        if (!weld_exact_positions) {
            return index;
        }
        const Vec3& position = soup.vertices[static_cast<std::size_t>(index)];
        if (!finite(position)) {
            throw std::invalid_argument("non-finite vertex coordinate");
        }
        const auto found = weld_map.find(position);
        if (found != weld_map.end()) {
            return found->second;
        }
        const int created = static_cast<int>(mesh.vertices_.size());
        mesh.vertices_.push_back(Vertex{position.x, position.y, position.z, -1});
        weld_map.emplace(position, created);
        return created;
    };

    mesh.faces_.reserve(soup.faces.size());
    mesh.halfedges_.reserve(soup.faces.size() * 3);
    std::unordered_map<std::uint64_t, std::vector<int>> groups;
    groups.reserve(soup.faces.size() * 2 + 1);

    for (int face_index = 0; face_index < static_cast<int>(soup.faces.size()); ++face_index) {
        const std::array<int, 3>& face = soup.faces[static_cast<std::size_t>(face_index)];
        const int i0 = map_index(face[0], face_index);
        const int i1 = map_index(face[1], face_index);
        const int i2 = map_index(face[2], face_index);
        if (i0 == i1 || i1 == i2 || i2 == i0) {
            ++mesh.skipped_degenerate_faces_;
            continue;
        }
        if (mesh.halfedges_.size() >
            static_cast<std::size_t>(std::numeric_limits<int>::max() - 3)) {
            throw std::invalid_argument("mesh exceeds the index range of this build");
        }

        const int stored_face = static_cast<int>(mesh.faces_.size());
        const int h0 = static_cast<int>(mesh.halfedges_.size());
        mesh.halfedges_.push_back(Halfedge{i0, stored_face, h0 + 1, h0 + 2, -1, -1});
        mesh.halfedges_.push_back(Halfedge{i1, stored_face, h0 + 2, h0, -1, -1});
        mesh.halfedges_.push_back(Halfedge{i2, stored_face, h0, h0 + 1, -1, -1});
        mesh.faces_.push_back(Face{h0});

        const int origins[3] = {i0, i1, i2};
        for (int corner = 0; corner < 3; ++corner) {
            const int halfedge = h0 + corner;
            Vertex& vertex = mesh.vertices_[static_cast<std::size_t>(origins[corner])];
            if (vertex.halfedge < 0) {
                vertex.halfedge = halfedge;
            }
            const int end = origins[(corner + 1) % 3];
            groups[edge_key(origins[corner], end)].push_back(halfedge);
        }
    }

    mesh.edges_.reserve(groups.size());
    for (auto& entry : groups) {
        const int v0 = static_cast<int>(entry.first >> 32);
        const int v1 = static_cast<int>(entry.first & 0xffffffffu);
        Edge edge;
        edge.v0 = v0;
        edge.v1 = v1;
        edge.halfedges = entry.second;
        edge.face_count = static_cast<int>(entry.second.size());
        edge.faces.reserve(entry.second.size());
        for (int halfedge : entry.second) {
            edge.faces.push_back(mesh.halfedges_[static_cast<std::size_t>(halfedge)].face);
        }

        const int edge_index = static_cast<int>(mesh.edges_.size());
        for (int halfedge : entry.second) {
            mesh.halfedges_[static_cast<std::size_t>(halfedge)].edge = edge_index;
        }

        if (entry.second.size() == 1) {
            edge.non_manifold = false;
        } else if (entry.second.size() == 2 &&
                   mesh.opposite_halfedges(entry.second[0], entry.second[1])) {
            mesh.halfedges_[static_cast<std::size_t>(entry.second[0])].twin = entry.second[1];
            mesh.halfedges_[static_cast<std::size_t>(entry.second[1])].twin = entry.second[0];
            edge.non_manifold = false;
        } else {
            // More than two faces, or two faces with the same direction.
            // Leave every twin unset and report the edge.
            edge.non_manifold = true;
        }
        mesh.edges_.push_back(std::move(edge));
    }

    if (mesh.skipped_degenerate_faces_ >
        std::numeric_limits<int>::max() - skipped_degenerate_faces) {
        throw std::invalid_argument("skipped degenerate face count overflows");
    }
    mesh.skipped_degenerate_faces_ += skipped_degenerate_faces;

    mesh.edge_index_.reserve(mesh.edges_.size() * 2 + 1);
    for (int index = 0; index < static_cast<int>(mesh.edges_.size()); ++index) {
        const Edge& edge = mesh.edges_[static_cast<std::size_t>(index)];
        mesh.edge_index_.emplace(edge_key(edge.v0, edge.v1), index);
    }

    mesh.validate();
    return mesh;
}

MeshStats HalfedgeMesh::stats() const {
    MeshStats stats;
    stats.vertices = vertex_count();
    stats.faces = face_count();
    stats.edges = edge_count();
    stats.boundary_loops = boundary_loop_count();
    stats.components = component_count();
    stats.non_manifold_edges = non_manifold_edge_count();
    stats.boundary_edges = boundary_edge_count();
    return stats;
}

TriangleSoup HalfedgeMesh::to_soup() const {
    TriangleSoup soup;
    soup.vertices.reserve(vertices_.size());
    for (const Vertex& vertex : vertices_) {
        soup.vertices.push_back(Vec3{vertex.x, vertex.y, vertex.z});
    }
    soup.faces.reserve(faces_.size());
    for (const Face& face : faces_) {
        const int h0 = face.halfedge;
        const int h1 = halfedges_[static_cast<std::size_t>(h0)].next;
        const int h2 = halfedges_[static_cast<std::size_t>(h1)].next;
        soup.faces.push_back({halfedges_[static_cast<std::size_t>(h0)].vertex,
                              halfedges_[static_cast<std::size_t>(h1)].vertex,
                              halfedges_[static_cast<std::size_t>(h2)].vertex});
    }
    return soup;
}

int HalfedgeMesh::boundary_edge_count() const {
    int count = 0;
    for (const Edge& edge : edges_) {
        if (edge.face_count == 1 && !edge.non_manifold) {
            ++count;
        }
    }
    return count;
}

int HalfedgeMesh::non_manifold_edge_count() const {
    int count = 0;
    for (const Edge& edge : edges_) {
        if (edge.non_manifold) {
            ++count;
        }
    }
    return count;
}

int HalfedgeMesh::next_boundary_halfedge(int halfedge) const {
    int current = halfedges_[static_cast<std::size_t>(halfedge)].next;
    const int limit = static_cast<int>(halfedges_.size());
    for (int step = 0; step < limit; ++step) {
        const Halfedge& candidate = halfedges_[static_cast<std::size_t>(current)];
        const Edge& edge = edges_[static_cast<std::size_t>(candidate.edge)];
        if (edge.face_count == 1 && !edge.non_manifold) {
            return current;
        }
        if (candidate.twin < 0) {
            return -1;
        }
        current = halfedges_[static_cast<std::size_t>(candidate.twin)].next;
    }
    return -1;
}

Vec3 HalfedgeMesh::face_normal_at(int halfedge) const {
    const int h0 = halfedge;
    const int h1 = halfedges_[static_cast<std::size_t>(h0)].next;
    const int h2 = halfedges_[static_cast<std::size_t>(h1)].next;
    const Vertex& a = vertices_[static_cast<std::size_t>(halfedges_[static_cast<std::size_t>(h0)].vertex)];
    const Vertex& b = vertices_[static_cast<std::size_t>(halfedges_[static_cast<std::size_t>(h1)].vertex)];
    const Vertex& c = vertices_[static_cast<std::size_t>(halfedges_[static_cast<std::size_t>(h2)].vertex)];
    const double ux = b.x - a.x;
    const double uy = b.y - a.y;
    const double uz = b.z - a.z;
    const double vx = c.x - a.x;
    const double vy = c.y - a.y;
    const double vz = c.z - a.z;
    double nx = uy * vz - uz * vy;
    double ny = uz * vx - ux * vz;
    double nz = ux * vy - uy * vx;
    const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (length < 1e-18) {
        return Vec3{0, 0, 0};
    }
    return Vec3{nx / length, ny / length, nz / length};
}

std::vector<int> HalfedgeMesh::boundary_loop_lengths() const {
    const std::vector<BoundaryLoop> loops = boundary_loops();
    std::vector<int> lengths;
    lengths.reserve(loops.size());
    for (const BoundaryLoop& loop : loops) {
        lengths.push_back(static_cast<int>(loop.vertices.size()));
    }
    return lengths;
}

std::vector<HalfedgeMesh::BoundaryLoop> HalfedgeMesh::boundary_loops() const {
    const int vertex_n = static_cast<int>(vertices_.size());
    const int halfedge_count = static_cast<int>(halfedges_.size());
    const int face_n = static_cast<int>(faces_.size());

    std::vector<int> boundary_degree(static_cast<std::size_t>(vertex_n), 0);
    std::vector<char> nonmanifold_edge_vertex(static_cast<std::size_t>(vertex_n), 0);
    for (const Edge& edge : edges_) {
        if (edge.non_manifold) {
            nonmanifold_edge_vertex[static_cast<std::size_t>(edge.v0)] = 1;
            nonmanifold_edge_vertex[static_cast<std::size_t>(edge.v1)] = 1;
        }
        if (edge.face_count == 1 && !edge.non_manifold && !edge.halfedges.empty()) {
            const int halfedge = edge.halfedges[0];
            const int origin = halfedges_[static_cast<std::size_t>(halfedge)].vertex;
            const int end = destination(halfedge);
            ++boundary_degree[static_cast<std::size_t>(origin)];
            ++boundary_degree[static_cast<std::size_t>(end)];
        }
    }

    std::vector<std::vector<int>> outgoing(static_cast<std::size_t>(vertex_n));
    for (int halfedge = 0; halfedge < halfedge_count; ++halfedge) {
        const int origin = halfedges_[static_cast<std::size_t>(halfedge)].vertex;
        if (origin >= 0 && origin < vertex_n) {
            outgoing[static_cast<std::size_t>(origin)].push_back(halfedge);
        }
    }

    std::vector<int> seen_stamp(static_cast<std::size_t>(std::max(face_n, 0)), 0);
    std::vector<int> umbrella_count(static_cast<std::size_t>(vertex_n), 0);
    int epoch = 1;
    auto step_forward = [this](int halfedge) {
        const int twin = halfedges_[static_cast<std::size_t>(halfedge)].twin;
        if (twin < 0) {
            return -1;
        }
        return halfedges_[static_cast<std::size_t>(twin)].next;
    };
    auto step_backward = [this](int halfedge) {
        const int previous = halfedges_[static_cast<std::size_t>(halfedge)].prev;
        const int twin = halfedges_[static_cast<std::size_t>(previous)].twin;
        if (twin < 0) {
            return -1;
        }
        return twin;
    };
    for (int vertex = 0; vertex < vertex_n; ++vertex) {
        const std::vector<int>& starts = outgoing[static_cast<std::size_t>(vertex)];
        if (starts.empty()) {
            continue;
        }
        if (epoch == std::numeric_limits<int>::max()) {
            std::fill(seen_stamp.begin(), seen_stamp.end(), 0);
            epoch = 1;
        }
        const int stamp = epoch++;
        int umbrellas = 0;
        for (int start : starts) {
            const int start_face = halfedges_[static_cast<std::size_t>(start)].face;
            if (start_face < 0 || start_face >= face_n ||
                seen_stamp[static_cast<std::size_t>(start_face)] == stamp) {
                continue;
            }
            ++umbrellas;
            seen_stamp[static_cast<std::size_t>(start_face)] = stamp;
            const auto walk = [&](int first, bool forward) {
                int current = first;
                for (int step = 0; step < halfedge_count; ++step) {
                    const int next = forward ? step_forward(current) : step_backward(current);
                    if (next < 0 || next == first || next >= halfedge_count) {
                        return;
                    }
                    if (halfedges_[static_cast<std::size_t>(next)].vertex != vertex) {
                        return;
                    }
                    const int face = halfedges_[static_cast<std::size_t>(next)].face;
                    if (face < 0 || face >= face_n ||
                        seen_stamp[static_cast<std::size_t>(face)] == stamp) {
                        return;
                    }
                    seen_stamp[static_cast<std::size_t>(face)] = stamp;
                    current = next;
                }
            };
            walk(start, true);
            walk(start, false);
        }
        umbrella_count[static_cast<std::size_t>(vertex)] = umbrellas;
    }

    std::vector<char> is_boundary(static_cast<std::size_t>(halfedge_count), 0);
    std::vector<int> boundary;
    boundary.reserve(static_cast<std::size_t>(halfedge_count));
    for (int index = 0; index < halfedge_count; ++index) {
        const Edge& edge = edges_[static_cast<std::size_t>(
            halfedges_[static_cast<std::size_t>(index)].edge)];
        if (edge.face_count == 1 && !edge.non_manifold) {
            is_boundary[static_cast<std::size_t>(index)] = 1;
            boundary.push_back(index);
        }
    }

    std::vector<char> visited(static_cast<std::size_t>(halfedge_count), 0);
    std::vector<BoundaryLoop> loops;
    // Last loop (1-based) that visited each vertex. One array shared by all
    // loops: a per-loop array of vertex_n entries made this O(loops * V).
    std::vector<int> vertex_loop_stamp(static_cast<std::size_t>(vertex_n), 0);
    for (int start : boundary) {
        if (visited[static_cast<std::size_t>(start)]) {
            continue;
        }
        int halfedge = start;
        std::vector<int> vertices_on_loop;
        std::vector<Vec3> normals;
        double perimeter = 0;
        bool closed = false;
        for (int step = 0; step <= halfedge_count; ++step) {
            visited[static_cast<std::size_t>(halfedge)] = 1;
            const int origin = halfedges_[static_cast<std::size_t>(halfedge)].vertex;
            const int end = destination(halfedge);
            vertices_on_loop.push_back(origin);
            normals.push_back(face_normal_at(halfedge));
            const Vertex& from = vertices_[static_cast<std::size_t>(origin)];
            const Vertex& to = vertices_[static_cast<std::size_t>(end)];
            const double dx = to.x - from.x;
            const double dy = to.y - from.y;
            const double dz = to.z - from.z;
            perimeter += std::sqrt(dx * dx + dy * dy + dz * dz);
            const int next = next_boundary_halfedge(halfedge);
            if (next < 0 || is_boundary[static_cast<std::size_t>(next)] == 0) {
                break;
            }
            if (next == start) {
                closed = true;
                break;
            }
            if (visited[static_cast<std::size_t>(next)]) {
                break;
            }
            halfedge = next;
        }
        if (!closed) {
            continue;
        }
        BoundaryLoop loop;
        loop.vertices = std::move(vertices_on_loop);
        loop.neighbor_normals = std::move(normals);
        loop.perimeter = perimeter;
        const int loop_stamp = static_cast<int>(loops.size()) + 1;
        for (int vertex : loop.vertices) {
            if (vertex < 0 || vertex >= vertex_n) {
                loop.nonmanifold_vertex = true;
                continue;
            }
            if (vertex_loop_stamp[static_cast<std::size_t>(vertex)] == loop_stamp) {
                loop.nonmanifold_vertex = true;
            }
            vertex_loop_stamp[static_cast<std::size_t>(vertex)] = loop_stamp;
            if (nonmanifold_edge_vertex[static_cast<std::size_t>(vertex)]) {
                loop.nonmanifold_edge = true;
            }
            if (boundary_degree[static_cast<std::size_t>(vertex)] != 2 ||
                umbrella_count[static_cast<std::size_t>(vertex)] != 1) {
                loop.nonmanifold_vertex = true;
            }
        }
        loops.push_back(std::move(loop));
    }
    return loops;
}

bool HalfedgeMesh::add_triangle(int v0, int v1, int v2) {
    const int vertex_n = static_cast<int>(vertices_.size());
    if (v0 < 0 || v1 < 0 || v2 < 0 || v0 >= vertex_n || v1 >= vertex_n || v2 >= vertex_n) {
        return false;
    }
    if (v0 == v1 || v1 == v2 || v2 == v0) {
        return false;
    }
    if (faces_.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        halfedges_.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() - 3) ||
        edges_.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() - 3)) {
        return false;
    }

    const int corner[3] = {v0, v1, v2};
    int edge_index[3] = {-1, -1, -1};
    int opposite[3] = {-1, -1, -1};
    for (int c = 0; c < 3; ++c) {
        const int start = corner[c];
        const int end = corner[(c + 1) % 3];
        const auto found = edge_index_.find(edge_key(start, end));
        if (found != edge_index_.end()) {
            edge_index[c] = found->second;
        }
        if (edge_index[c] < 0) {
            continue;
        }
        const Edge& edge = edges_[static_cast<std::size_t>(edge_index[c])];
        if (edge.non_manifold || edge.face_count != 1 || edge.halfedges.size() != 1) {
            return false;
        }
        const int existing = edge.halfedges[0];
        if (halfedges_[static_cast<std::size_t>(existing)].vertex != end ||
            destination(existing) != start) {
            return false;
        }
        opposite[c] = existing;
    }
    if ((edge_index[0] >= 0 &&
         (edge_index[0] == edge_index[1] || edge_index[0] == edge_index[2])) ||
        (edge_index[1] >= 0 && edge_index[1] == edge_index[2])) {
        return false;
    }

    const int face_index = static_cast<int>(faces_.size());
    const int h0 = static_cast<int>(halfedges_.size());
    halfedges_.push_back(Halfedge{v0, face_index, h0 + 1, h0 + 2, -1, -1});
    halfedges_.push_back(Halfedge{v1, face_index, h0 + 2, h0, -1, -1});
    halfedges_.push_back(Halfedge{v2, face_index, h0, h0 + 1, -1, -1});
    faces_.push_back(Face{h0});

    for (int c = 0; c < 3; ++c) {
        const int halfedge = h0 + c;
        const int start = corner[c];
        const int end = corner[(c + 1) % 3];
        Vertex& vertex = vertices_[static_cast<std::size_t>(start)];
        if (vertex.halfedge < 0) {
            vertex.halfedge = halfedge;
        }
        if (edge_index[c] < 0) {
            Edge created;
            created.v0 = std::min(start, end);
            created.v1 = std::max(start, end);
            created.face_count = 1;
            created.non_manifold = false;
            created.halfedges.push_back(halfedge);
            created.faces.push_back(face_index);
            const int created_index = static_cast<int>(edges_.size());
            const std::uint64_t created_key = edge_key(created.v0, created.v1);
            halfedges_[static_cast<std::size_t>(halfedge)].edge = created_index;
            edges_.push_back(std::move(created));
            edge_index_.emplace(created_key, created_index);
        } else {
            Edge& edge = edges_[static_cast<std::size_t>(edge_index[c])];
            const int existing = opposite[c];
            halfedges_[static_cast<std::size_t>(halfedge)].twin = existing;
            halfedges_[static_cast<std::size_t>(existing)].twin = halfedge;
            halfedges_[static_cast<std::size_t>(halfedge)].edge = edge_index[c];
            edge.face_count = 2;
            edge.non_manifold = false;
            edge.halfedges.push_back(halfedge);
            edge.faces.push_back(face_index);
        }
    }
    // No validate() here: it is O(mesh size) and this runs once per added
    // triangle. Callers validate once per batch with validate_invariants().
    return true;
}

bool HalfedgeMesh::add_triangles(const std::vector<std::array<int, 3>>& triangles) {
    const int face_count_before = static_cast<int>(faces_.size());
    const int edge_count_before = static_cast<int>(edges_.size());
    for (const std::array<int, 3>& triangle : triangles) {
        if (!add_triangle(triangle[0], triangle[1], triangle[2])) {
            truncate_appended(face_count_before, edge_count_before);
            return false;
        }
    }
    return true;
}

// Undo add_triangle() for every face at index >= face_count. add_triangle()
// appends its half-edges, faces and newly created edges at the end, and it
// only changes an existing edge by turning a boundary edge into a manifold
// pair, so each step is reversed here without touching the rest of the mesh.
void HalfedgeMesh::truncate_appended(int face_count, int edge_count) {
    const int first_halfedge = face_count * 3;
    const int halfedge_n = static_cast<int>(halfedges_.size());
    // Existing edges that an appended half-edge paired: back to boundary.
    for (int halfedge = first_halfedge; halfedge < halfedge_n; ++halfedge) {
        const Halfedge& appended = halfedges_[static_cast<std::size_t>(halfedge)];
        if (appended.edge < 0 || appended.edge >= edge_count) {
            continue;
        }
        Edge& edge = edges_[static_cast<std::size_t>(appended.edge)];
        edge.halfedges.pop_back();
        edge.faces.pop_back();
        edge.face_count = 1;
        edge.non_manifold = false;
        halfedges_[static_cast<std::size_t>(edge.halfedges[0])].twin = -1;
    }
    // Edges created by the appended faces.
    for (int index = static_cast<int>(edges_.size()) - 1; index >= edge_count; --index) {
        const Edge& edge = edges_[static_cast<std::size_t>(index)];
        edge_index_.erase(edge_key(edge.v0, edge.v1));
    }
    edges_.resize(static_cast<std::size_t>(edge_count));
    // add_triangle() only sets a vertex's half-edge when it had none.
    for (int halfedge = first_halfedge; halfedge < halfedge_n; ++halfedge) {
        Vertex& vertex = vertices_[static_cast<std::size_t>(
            halfedges_[static_cast<std::size_t>(halfedge)].vertex)];
        if (vertex.halfedge >= first_halfedge) {
            vertex.halfedge = -1;
        }
    }
    halfedges_.resize(static_cast<std::size_t>(first_halfedge));
    faces_.resize(static_cast<std::size_t>(face_count));
}

int HalfedgeMesh::component_count() const {
    const int face_count = static_cast<int>(faces_.size());
    if (face_count == 0) {
        return 0;
    }
    std::vector<int> parent(static_cast<std::size_t>(face_count));
    for (int face = 0; face < face_count; ++face) {
        parent[static_cast<std::size_t>(face)] = face;
    }
    auto find_root = [&parent](int face) {
        int root = face;
        while (parent[static_cast<std::size_t>(root)] != root) {
            parent[static_cast<std::size_t>(root)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(root)])];
            root = parent[static_cast<std::size_t>(root)];
        }
        return root;
    };
    for (const Edge& edge : edges_) {
        if (edge.faces.size() < 2) {
            continue;
        }
        const int root = find_root(edge.faces.front());
        for (std::size_t index = 1; index < edge.faces.size(); ++index) {
            const int other = find_root(edge.faces[index]);
            if (other != root) {
                parent[static_cast<std::size_t>(other)] = root;
            }
        }
    }
    int components = 0;
    for (int face = 0; face < face_count; ++face) {
        if (find_root(face) == face) {
            ++components;
        }
    }
    return components;
}

std::vector<NonManifoldEdge> HalfedgeMesh::non_manifold_edges() const {
    std::vector<NonManifoldEdge> edges;
    for (const Edge& edge : edges_) {
        if (!edge.non_manifold) {
            continue;
        }
        NonManifoldEdge item;
        item.v0 = edge.v0;
        item.v1 = edge.v1;
        item.face_count = edge.face_count;
        edges.push_back(item);
    }
    std::sort(edges.begin(), edges.end(), [](const NonManifoldEdge& a, const NonManifoldEdge& b) {
        if (a.v0 != b.v0) {
            return a.v0 < b.v0;
        }
        return a.v1 < b.v1;
    });
    return edges;
}

std::vector<EdgeSegment> HalfedgeMesh::non_manifold_edge_segments(int max_segments) const {
    std::vector<EdgeSegment> segments;
    if (max_segments <= 0) {
        return segments;
    }
    const std::vector<NonManifoldEdge> edges = non_manifold_edges();
    segments.reserve(std::min<std::size_t>(edges.size(), static_cast<std::size_t>(max_segments)));
    for (const NonManifoldEdge& edge : edges) {
        if (static_cast<int>(segments.size()) >= max_segments) {
            break;
        }
        const Vertex& a = vertices_[static_cast<std::size_t>(edge.v0)];
        const Vertex& b = vertices_[static_cast<std::size_t>(edge.v1)];
        segments.push_back(EdgeSegment{Vec3{a.x, a.y, a.z}, Vec3{b.x, b.y, b.z}, edge.face_count});
    }
    return segments;
}

void HalfedgeMesh::validate() const {
    const int vertex_n = static_cast<int>(vertices_.size());
    const int halfedge_n = static_cast<int>(halfedges_.size());
    const int face_n = static_cast<int>(faces_.size());
    const int edge_n = static_cast<int>(edges_.size());
    if (static_cast<long long>(face_n) * 3 != halfedge_n) {
        invariant("halfedge count is not three per face");
    }

    for (int vertex_index = 0; vertex_index < vertex_n; ++vertex_index) {
        const int halfedge = vertices_[static_cast<std::size_t>(vertex_index)].halfedge;
        if (halfedge < 0) {
            continue;
        }
        if (halfedge >= halfedge_n ||
            halfedges_[static_cast<std::size_t>(halfedge)].vertex != vertex_index) {
            invariant("vertex outgoing halfedge");
        }
    }

    for (int face_index = 0; face_index < face_n; ++face_index) {
        const int h0 = faces_[static_cast<std::size_t>(face_index)].halfedge;
        if (h0 < 0 || h0 >= halfedge_n) {
            invariant("face halfedge");
        }
        const int h1 = halfedges_[static_cast<std::size_t>(h0)].next;
        const int h2 = halfedges_[static_cast<std::size_t>(h1)].next;
        if (h1 < 0 || h2 < 0 || h1 >= halfedge_n || h2 >= halfedge_n ||
            halfedges_[static_cast<std::size_t>(h2)].next != h0) {
            invariant("face cycle");
        }
        if (halfedges_[static_cast<std::size_t>(h1)].prev != h0 ||
            halfedges_[static_cast<std::size_t>(h2)].prev != h1 ||
            halfedges_[static_cast<std::size_t>(h0)].prev != h2) {
            invariant("prev link");
        }
        const int v0 = halfedges_[static_cast<std::size_t>(h0)].vertex;
        const int v1 = halfedges_[static_cast<std::size_t>(h1)].vertex;
        const int v2 = halfedges_[static_cast<std::size_t>(h2)].vertex;
        if (v0 == v1 || v1 == v2 || v2 == v0 || v0 < 0 || v1 < 0 || v2 < 0 || v0 >= vertex_n ||
            v1 >= vertex_n || v2 >= vertex_n) {
            invariant("face vertices");
        }
        if (halfedges_[static_cast<std::size_t>(h0)].face != face_index ||
            halfedges_[static_cast<std::size_t>(h1)].face != face_index ||
            halfedges_[static_cast<std::size_t>(h2)].face != face_index) {
            invariant("halfedge face");
        }
    }

    for (int halfedge_index = 0; halfedge_index < halfedge_n; ++halfedge_index) {
        const Halfedge& halfedge = halfedges_[static_cast<std::size_t>(halfedge_index)];
        if (halfedge.edge < 0 || halfedge.edge >= edge_n) {
            invariant("halfedge edge");
        }
        if (halfedge.twin < 0) {
            continue;
        }
        if (halfedge.twin >= halfedge_n) {
            invariant("twin range");
        }
        const Halfedge& twin = halfedges_[static_cast<std::size_t>(halfedge.twin)];
        if (twin.twin != halfedge_index || twin.vertex != destination(halfedge_index) ||
            halfedge.vertex != destination(halfedge.twin)) {
            invariant("twin symmetry");
        }
        const Edge& edge = edges_[static_cast<std::size_t>(halfedge.edge)];
        if (edge.non_manifold || edge.face_count != 2) {
            invariant("twin on a non-manifold edge");
        }
    }

    if (static_cast<int>(edge_index_.size()) != edge_n) {
        invariant("edge index size");
    }
    for (int edge_index = 0; edge_index < edge_n; ++edge_index) {
        const Edge& edge = edges_[static_cast<std::size_t>(edge_index)];
        const auto found = edge_index_.find(edge_key(edge.v0, edge.v1));
        if (found == edge_index_.end() || found->second != edge_index) {
            invariant("edge index");
        }
    }

    for (const Edge& edge : edges_) {
        if (edge.v0 < 0 || edge.v1 < 0 || edge.v0 >= edge.v1 ||
            static_cast<int>(edge.halfedges.size()) != edge.face_count ||
            static_cast<int>(edge.faces.size()) != edge.face_count) {
            invariant("edge record");
        }
        if (edge.face_count == 1) {
            if (edge.non_manifold ||
                halfedges_[static_cast<std::size_t>(edge.halfedges[0])].twin != -1) {
                invariant("boundary edge");
            }
        } else if (edge.face_count == 2 && !edge.non_manifold) {
            const int a = edge.halfedges[0];
            const int b = edge.halfedges[1];
            if (halfedges_[static_cast<std::size_t>(a)].twin != b ||
                halfedges_[static_cast<std::size_t>(b)].twin != a) {
                invariant("manifold pairing");
            }
        } else if (!edge.non_manifold) {
            invariant("unclassified edge");
        } else {
            for (int halfedge : edge.halfedges) {
                if (halfedges_[static_cast<std::size_t>(halfedge)].twin != -1) {
                    invariant("non-manifold edge was paired");
                }
            }
        }
    }
}

}  // namespace meshready
