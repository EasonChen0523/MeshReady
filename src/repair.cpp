#include "meshready/repair.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace meshready {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct DVec3 {
    double x = 0;
    double y = 0;
    double z = 0;
};

DVec3 to_dvec(const Vec3& value) { return DVec3{value.x, value.y, value.z}; }

DVec3 sub(const DVec3& a, const DVec3& b) { return DVec3{a.x - b.x, a.y - b.y, a.z - b.z}; }

DVec3 cross(const DVec3& a, const DVec3& b) {
    return DVec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot(const DVec3& a, const DVec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

double length(const DVec3& value) { return std::sqrt(dot(value, value)); }

DVec3 newell_normal(const std::vector<DVec3>& polygon) {
    DVec3 normal;
    const int count = static_cast<int>(polygon.size());
    for (int index = 0; index < count; ++index) {
        const DVec3& current = polygon[static_cast<std::size_t>(index)];
        const DVec3& next = polygon[static_cast<std::size_t>((index + 1) % count)];
        normal.x += (current.y - next.y) * (current.z + next.z);
        normal.y += (current.z - next.z) * (current.x + next.x);
        normal.z += (current.x - next.x) * (current.y + next.y);
    }
    return normal;
}

// Angle between normals, in [0, pi]. A missing normal is treated as a fold.
double dihedral_angle(const DVec3& left, const DVec3& right) {
    const double left_length = length(left);
    const double right_length = length(right);
    if (left_length < 1e-18 || right_length < 1e-18) {
        return kPi;
    }
    double cosine = dot(left, right) / (left_length * right_length);
    cosine = std::max(-1.0, std::min(1.0, cosine));
    return std::acos(cosine);
}

struct PreparedLoop {
    std::vector<int> ids;
    std::vector<DVec3> points;
    // Unit normal of the existing face across polygon edge i -> (i + 1) % n.
    std::vector<DVec3> edge_normals;
    DVec3 reference;
    bool have_reference = false;
};

PreparedLoop prepare_loop(const HalfedgeMesh::BoundaryLoop& loop, const std::vector<Vec3>& positions) {
    PreparedLoop prepared;
    const int count = static_cast<int>(loop.vertices.size());
    prepared.ids.resize(static_cast<std::size_t>(count));
    prepared.points.resize(static_cast<std::size_t>(count));
    prepared.edge_normals.resize(static_cast<std::size_t>(count));
    // The boundary walk keeps the existing face on the left, so it runs
    // clockwise around the hole when those faces use the mesh's winding.
    // Reversing the walk makes the polygon agree with the neighboring faces.
    for (int index = 0; index < count; ++index) {
        const int walk = count - 1 - index;
        const int vertex = loop.vertices[static_cast<std::size_t>(walk)];
        prepared.ids[static_cast<std::size_t>(index)] = vertex;
        prepared.points[static_cast<std::size_t>(index)] =
            to_dvec(positions[static_cast<std::size_t>(vertex)]);
    }
    for (int index = 0; index < count; ++index) {
        const int walk = (count - 2 - index + count) % count;
        prepared.edge_normals[static_cast<std::size_t>(index)] =
            to_dvec(loop.neighbor_normals[static_cast<std::size_t>(walk)]);
    }
    prepared.reference = newell_normal(prepared.points);
    prepared.have_reference = length(prepared.reference) > 1e-12;
    return prepared;
}

bool loop_is_larger(const HalfedgeMesh::BoundaryLoop& left, const HalfedgeMesh::BoundaryLoop& right) {
    const int left_edges = static_cast<int>(left.vertices.size());
    const int right_edges = static_cast<int>(right.vertices.size());
    if (left_edges != right_edges) {
        return left_edges > right_edges;
    }
    const double scale = std::max(1.0, std::abs(left.perimeter));
    return left.perimeter > right.perimeter + 1e-9 * scale;
}

// Liepa 2003 style weight: triangle area, increased when the dihedral angle
// with an already known neighbor is large. Inverted or empty triangles are
// rejected so the patch stays on the same side as the boundary polygon.
double triangle_weight(const PreparedLoop& loop, const std::vector<std::vector<int>>& choice, int i,
                       int k, int j) {
    const DVec3& a = loop.points[static_cast<std::size_t>(i)];
    const DVec3& b = loop.points[static_cast<std::size_t>(k)];
    const DVec3& c = loop.points[static_cast<std::size_t>(j)];
    const DVec3 normal = cross(sub(b, a), sub(c, a));
    const double area = 0.5 * length(normal);
    if (!(area > 1e-14)) {
        return std::numeric_limits<double>::infinity();
    }
    if (loop.have_reference && dot(normal, loop.reference) < 0.0) {
        return std::numeric_limits<double>::infinity();
    }

    const int count = static_cast<int>(loop.ids.size());
    double angle_sum = 0;
    int angle_count = 0;
    const auto add_angle = [&](const DVec3& neighbor) {
        angle_sum += dihedral_angle(normal, neighbor);
        ++angle_count;
    };
    const auto subtriangle_normal = [&](int left, int right) {
        const int mid = choice[static_cast<std::size_t>(left)][static_cast<std::size_t>(right)];
        const DVec3& p0 = loop.points[static_cast<std::size_t>(left)];
        const DVec3& p1 = loop.points[static_cast<std::size_t>(mid)];
        const DVec3& p2 = loop.points[static_cast<std::size_t>(right)];
        return cross(sub(p1, p0), sub(p2, p0));
    };

    if (k == i + 1) {
        add_angle(loop.edge_normals[static_cast<std::size_t>(i)]);
    } else {
        const int mid = choice[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)];
        if (mid < 0) {
            return std::numeric_limits<double>::infinity();
        }
        add_angle(subtriangle_normal(i, k));
    }
    if (j == k + 1) {
        add_angle(loop.edge_normals[static_cast<std::size_t>(k)]);
    } else {
        const int mid = choice[static_cast<std::size_t>(k)][static_cast<std::size_t>(j)];
        if (mid < 0) {
            return std::numeric_limits<double>::infinity();
        }
        add_angle(subtriangle_normal(k, j));
    }
    if (i == 0 && j == count - 1) {
        add_angle(loop.edge_normals[static_cast<std::size_t>(count - 1)]);
    }

    double scale = 1.0;
    if (angle_count > 0) {
        scale += (angle_sum / static_cast<double>(angle_count)) / kPi;
    }
    return area * scale;
}

std::vector<std::array<int, 3>> fan_triangles(const PreparedLoop& loop) {
    std::vector<std::array<int, 3>> triangles;
    const int count = static_cast<int>(loop.ids.size());
    for (int index = 1; index + 1 < count; ++index) {
        const int v0 = loop.ids[0];
        const int v1 = loop.ids[static_cast<std::size_t>(index)];
        const int v2 = loop.ids[static_cast<std::size_t>(index + 1)];
        if (v0 == v1 || v1 == v2 || v2 == v0) {
            return {};
        }
        // The dynamic program rejects empty and backwards triangles; the fan
        // must apply the same checks, or a collinear loop would write a
        // zero-area face into the output and count it as filled.
        const DVec3& a = loop.points[0];
        const DVec3& b = loop.points[static_cast<std::size_t>(index)];
        const DVec3& c = loop.points[static_cast<std::size_t>(index + 1)];
        const DVec3 normal = cross(sub(b, a), sub(c, a));
        if (!(0.5 * length(normal) > 1e-14)) {
            return {};
        }
        if (loop.have_reference && dot(normal, loop.reference) < 0.0) {
            return {};
        }
        triangles.push_back({v0, v1, v2});
    }
    if (static_cast<int>(triangles.size()) != count - 2) {
        return {};
    }
    return triangles;
}

std::vector<std::array<int, 3>> triangulate_loop(const PreparedLoop& loop) {
    const int count = static_cast<int>(loop.ids.size());
    if (count < 3) {
        return {};
    }
    // Defence in depth for direct library callers: the caller-facing cap is
    // enforced at the CLI, viewer, and WebAssembly entry points, but the
    // dynamic program itself must never run in O(n^3) time on an unbounded n.
    if (count > kMaxBoundaryEdges) {
        return {};
    }
    const double infinity = std::numeric_limits<double>::infinity();
    std::vector<std::vector<double>> cost(static_cast<std::size_t>(count),
                                          std::vector<double>(static_cast<std::size_t>(count), infinity));
    std::vector<std::vector<int>> choice(static_cast<std::size_t>(count),
                                         std::vector<int>(static_cast<std::size_t>(count), -1));
    for (int index = 0; index + 1 < count; ++index) {
        cost[static_cast<std::size_t>(index)][static_cast<std::size_t>(index + 1)] = 0;
    }

    for (int span = 2; span < count; ++span) {
        for (int i = 0; i + span < count; ++i) {
            const int j = i + span;
            double best = infinity;
            int best_k = -1;
            for (int k = i + 1; k < j; ++k) {
                const double left = cost[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)];
                const double right = cost[static_cast<std::size_t>(k)][static_cast<std::size_t>(j)];
                if (!std::isfinite(left) || !std::isfinite(right)) {
                    continue;
                }
                const double weight = triangle_weight(loop, choice, i, k, j);
                if (!std::isfinite(weight)) {
                    continue;
                }
                const double total = left + right + weight;
                if (total < best) {
                    best = total;
                    best_k = k;
                }
            }
            cost[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = best;
            choice[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = best_k;
        }
    }

    if (!std::isfinite(cost[0][static_cast<std::size_t>(count - 1)])) {
        return fan_triangles(loop);
    }

    struct Frame {
        int i = 0;
        int j = 0;
        int stage = 0;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{0, count - 1, 0});
    std::vector<std::array<int, 3>> triangles;
    bool covered = true;
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        if (frame.j <= frame.i + 1) {
            continue;
        }
        const int k = choice[static_cast<std::size_t>(frame.i)][static_cast<std::size_t>(frame.j)];
        if (k <= frame.i || k >= frame.j) {
            covered = false;
            break;
        }
        if (frame.stage == 0) {
            stack.push_back(Frame{frame.i, frame.j, 1});
            stack.push_back(Frame{k, frame.j, 0});
            stack.push_back(Frame{frame.i, k, 0});
            continue;
        }
        const int v0 = loop.ids[static_cast<std::size_t>(frame.i)];
        const int v1 = loop.ids[static_cast<std::size_t>(k)];
        const int v2 = loop.ids[static_cast<std::size_t>(frame.j)];
        if (v0 == v1 || v1 == v2 || v2 == v0) {
            covered = false;
            break;
        }
        triangles.push_back({v0, v1, v2});
    }
    if (!covered || static_cast<int>(triangles.size()) != count - 2) {
        return fan_triangles(loop);
    }
    return triangles;
}

void skip_loop(RepairReport& report, int edge_count, const char* reason) {
    SkippedBoundary skipped;
    skipped.edge_count = edge_count;
    skipped.reason = reason;
    report.skipped.push_back(std::move(skipped));
}

// A fan diagonal of a genuine hole is a new edge: it joins two boundary
// vertices across empty space, so it cannot already exist in the mesh. When
// a lone loop's fan diagonal is already a mesh edge, the loop encloses
// triangles that are already there, so it is the outer boundary of an open
// surface rather than a hole. Only the diagonals are checked: the loop's own
// boundary edges exist by definition.
bool loop_reuses_existing_edge(const PreparedLoop& loop,
                               const std::unordered_set<std::uint64_t>& mesh_edges) {
    const int count = static_cast<int>(loop.ids.size());
    for (int index = 2; index + 1 < count; ++index) {
        const int first = loop.ids[0];
        const int second = loop.ids[static_cast<std::size_t>(index)];
        const int low = std::min(first, second);
        const int high = std::max(first, second);
        const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(low)) << 32) |
                                  static_cast<std::uint32_t>(high);
        if (mesh_edges.find(key) != mesh_edges.end()) {
            return true;
        }
    }
    return false;
}

}  // namespace

RepairReport fill_small_holes(HalfedgeMesh& mesh, int max_boundary_edges) {
    // TODO(repair): Liepa 2003 refines the patch (subdivide edges that are long
    // compared with the surrounding mesh) and fairs only the new interior
    // vertices. Neither step is implemented here.
    RepairReport report;
    report.max_boundary_edges = max_boundary_edges;

    const std::vector<HalfedgeMesh::BoundaryLoop> loops = mesh.boundary_loops();
    report.boundary_loops_found = static_cast<int>(loops.size());
    if (loops.empty()) {
        return report;
    }

    int largest = 0;
    for (int index = 1; index < report.boundary_loops_found; ++index) {
        if (loop_is_larger(loops[static_cast<std::size_t>(index)], loops[static_cast<std::size_t>(largest)])) {
            largest = index;
        }
    }
    const bool protect_largest = loops.size() >= 2;
    const TriangleSoup soup = mesh.to_soup();
    const std::vector<Vec3> positions = soup.vertices;
    // Undirected edges of the mesh as it is now, used only by the lone-loop
    // pre-check below. Built lazily: a mesh with several loops never needs it.
    std::unordered_set<std::uint64_t> mesh_edges;
    if (loops.size() == 1) {
        for (const std::array<int, 3>& face : soup.faces) {
            for (int corner = 0; corner < 3; ++corner) {
                const int first = face[static_cast<std::size_t>(corner)];
                const int second = face[static_cast<std::size_t>((corner + 1) % 3)];
                const int low = std::min(first, second);
                const int high = std::max(first, second);
                mesh_edges.insert((static_cast<std::uint64_t>(static_cast<std::uint32_t>(low)) << 32) |
                                  static_cast<std::uint32_t>(high));
            }
        }
    }
    bool filled_largest = false;

    for (int index = 0; index < report.boundary_loops_found; ++index) {
        const HalfedgeMesh::BoundaryLoop& loop = loops[static_cast<std::size_t>(index)];
        const int edges = static_cast<int>(loop.vertices.size());
        if (loop.nonmanifold_edge) {
            skip_loop(report, edges, "touches non-manifold edge");
            continue;
        }
        if (loop.nonmanifold_vertex) {
            skip_loop(report, edges, "touches non-manifold vertex");
            continue;
        }
        if (protect_largest && index == largest) {
            skip_loop(report, edges, "largest boundary preserved");
            continue;
        }
        if (edges > max_boundary_edges) {
            skip_loop(report, edges, "exceeds max_boundary_edges");
            continue;
        }
        if (edges > kMaxBoundaryEdges) {
            skip_loop(report, edges, "boundary too long to triangulate");
            continue;
        }
        if (edges < 3) {
            skip_loop(report, edges, "degenerate boundary");
            continue;
        }

        const PreparedLoop prepared = prepare_loop(loop, positions);
        if (loops.size() == 1 && loop_reuses_existing_edge(prepared, mesh_edges)) {
            skip_loop(report, edges, "boundary is the outer boundary of an open surface");
            continue;
        }
        const std::vector<std::array<int, 3>> triangles = triangulate_loop(prepared);
        if (triangles.empty()) {
            skip_loop(report, edges, "cannot triangulate boundary");
            continue;
        }

        const TriangleSoup checkpoint = mesh.to_soup();
        const int skipped_before = mesh.skipped_degenerate_face_count();
        bool added = true;
        for (const std::array<int, 3>& triangle : triangles) {
            if (!mesh.add_triangle(triangle[0], triangle[1], triangle[2])) {
                added = false;
                break;
            }
        }
        if (!added) {
            mesh = HalfedgeMesh::from_soup(checkpoint, false, skipped_before);
            // A patch that cannot be inserted reuses edges the mesh already
            // has, which for a lone loop means the loop encloses triangles
            // that are already there. Reporting it as degenerate hid that.
            if (loops.size() == 1) {
                skip_loop(report, edges, "boundary is the outer boundary of an open surface");
            } else {
                skip_loop(report, edges, "could not insert patch");
            }
            continue;
        }
        report.holes_filled += 1;
        report.faces_added += static_cast<int>(triangles.size());
        if (index == largest) {
            filled_largest = true;
        }
    }

    report.holes_skipped = static_cast<int>(report.skipped.size());
    report.largest_boundary_preserved = !filled_largest;
    return report;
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
