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

HalfedgeMesh HalfedgeMesh::from_soup(const TriangleSoup& soup, bool weld_exact_positions) {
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

std::vector<int> HalfedgeMesh::boundary_loop_lengths() const {
    const int halfedge_count = static_cast<int>(halfedges_.size());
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
    std::vector<int> lengths;
    for (int start : boundary) {
        if (visited[static_cast<std::size_t>(start)]) {
            continue;
        }
        int halfedge = start;
        int length = 0;
        bool closed = false;
        for (int step = 0; step <= halfedge_count; ++step) {
            visited[static_cast<std::size_t>(halfedge)] = 1;
            ++length;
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
        if (closed) {
            lengths.push_back(length);
        }
    }
    return lengths;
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
