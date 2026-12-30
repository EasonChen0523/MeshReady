#include "meshready/repair.hpp"

#include "repair_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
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
    // Undirected edges the mesh already has, or null. When set, a patch
    // triangle may not use an existing edge as a diagonal: add_triangle()
    // would reject it and the whole patch would be rolled back. This
    // happens when a dangling sliver triangle sits on the hole rim and the
    // dynamic program picks its back side as an ear.
    const std::unordered_set<std::uint64_t>* existing_edges = nullptr;
};

std::uint64_t undirected_edge_key(int first, int second) {
    const int low = std::min(first, second);
    const int high = std::max(first, second);
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(low)) << 32) |
           static_cast<std::uint32_t>(high);
}

// True when polygon positions a and b (a < b) are joined by an edge the mesh
// already has and that edge is a diagonal of the polygon, not one of its
// sides. Polygon sides always exist (they are the hole boundary).
bool diagonal_exists(const PreparedLoop& loop, int a, int b) {
    if (loop.existing_edges == nullptr) {
        return false;
    }
    const int count = static_cast<int>(loop.ids.size());
    if (b == a + 1 || (a == 0 && b == count - 1)) {
        return false;
    }
    return loop.existing_edges->count(undirected_edge_key(loop.ids[static_cast<std::size_t>(a)],
                                                          loop.ids[static_cast<std::size_t>(b)])) != 0;
}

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
    if (diagonal_exists(loop, i, k) || diagonal_exists(loop, k, j) || diagonal_exists(loop, i, j)) {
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
        if (diagonal_exists(loop, 0, index) || diagonal_exists(loop, index, index + 1) ||
            diagonal_exists(loop, 0, index + 1)) {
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

// --- Second attempt for twisted loops ---------------------------------------
//
// The program above rejects every triangle that faces away from the loop's
// average normal (Newell). On a noisy or curved rim the loop can fold over
// itself when seen along that one direction, and then no triangulation passes
// the check, though the hole is easy to close in 3D. When the strict program
// and the fan both fail, the loop is triangulated again without the average
// normal: Liepa's original order, smallest worst dihedral angle first, then
// smallest area. Facing is then judged locally, against the neighbors, and
// the result is only used if it passes check_relaxed_patch().

struct RelaxedCost {
    double angle = std::numeric_limits<double>::infinity();
    double area = std::numeric_limits<double>::infinity();
};

bool relaxed_less(const RelaxedCost& left, const RelaxedCost& right) {
    constexpr double kAngleTie = 1e-9;
    if (left.angle < right.angle - kAngleTie) {
        return true;
    }
    if (right.angle < left.angle - kAngleTie) {
        return false;
    }
    return left.area < right.area;
}

DVec3 triangle_normal(const PreparedLoop& loop, int a, int b, int c) {
    const DVec3& p0 = loop.points[static_cast<std::size_t>(a)];
    const DVec3& p1 = loop.points[static_cast<std::size_t>(b)];
    const DVec3& p2 = loop.points[static_cast<std::size_t>(c)];
    return cross(sub(p1, p0), sub(p2, p0));
}

std::vector<std::array<int, 3>> triangulate_loop_relaxed(const PreparedLoop& loop) {
    const int count = static_cast<int>(loop.ids.size());
    if (count < 4 || count > kMaxBoundaryEdges) {
        return {};
    }
    const auto at = [count](int i, int j) {
        return static_cast<std::size_t>(i) * static_cast<std::size_t>(count) + static_cast<std::size_t>(j);
    };
    std::vector<RelaxedCost> cost(static_cast<std::size_t>(count) * static_cast<std::size_t>(count));
    std::vector<int> choice(cost.size(), -1);
    for (int index = 0; index + 1 < count; ++index) {
        cost[at(index, index + 1)] = RelaxedCost{0, 0};
    }
    for (int span = 2; span < count; ++span) {
        for (int i = 0; i + span < count; ++i) {
            const int j = i + span;
            RelaxedCost best;
            int best_k = -1;
            for (int k = i + 1; k < j; ++k) {
                const RelaxedCost& left = cost[at(i, k)];
                const RelaxedCost& right = cost[at(k, j)];
                if (!std::isfinite(left.angle) || !std::isfinite(right.angle)) {
                    continue;
                }
                const DVec3 normal = triangle_normal(loop, i, k, j);
                const double area = 0.5 * length(normal);
                if (!(area > 1e-14)) {
                    continue;
                }
                if (diagonal_exists(loop, i, k) || diagonal_exists(loop, k, j) ||
                    diagonal_exists(loop, i, j)) {
                    continue;
                }
                double worst = std::max(left.angle, right.angle);
                const auto neighbor = [&](int from, int to) {
                    if (to == from + 1) {
                        return loop.edge_normals[static_cast<std::size_t>(from)];
                    }
                    return triangle_normal(loop, from, choice[at(from, to)], to);
                };
                worst = std::max(worst, dihedral_angle(normal, neighbor(i, k)));
                worst = std::max(worst, dihedral_angle(normal, neighbor(k, j)));
                if (i == 0 && j == count - 1) {
                    worst = std::max(worst, dihedral_angle(
                                                normal, loop.edge_normals[static_cast<std::size_t>(count - 1)]));
                }
                const RelaxedCost total{worst, left.area + right.area + area};
                if (relaxed_less(total, best)) {
                    best = total;
                    best_k = k;
                }
            }
            cost[at(i, j)] = best;
            choice[at(i, j)] = best_k;
        }
    }
    if (!std::isfinite(cost[at(0, count - 1)].angle)) {
        return {};
    }
    std::vector<std::array<int, 3>> triangles;
    std::vector<std::pair<int, int>> stack{{0, count - 1}};
    while (!stack.empty()) {
        const std::pair<int, int> range = stack.back();
        stack.pop_back();
        if (range.second <= range.first + 1) {
            continue;
        }
        const int k = choice[at(range.first, range.second)];
        if (k <= range.first || k >= range.second) {
            return {};
        }
        triangles.push_back({range.first, k, range.second});
        stack.push_back({range.first, k});
        stack.push_back({k, range.second});
    }
    if (static_cast<int>(triangles.size()) != count - 2) {
        return {};
    }
    return triangles;  // polygon positions, not vertex ids
}

// Segment p-q crosses the inside of triangle a-b-c (not just its border).
bool segment_crosses_triangle(const DVec3& p, const DVec3& q, const DVec3& a, const DVec3& b,
                              const DVec3& c) {
    const DVec3 e1 = sub(b, a);
    const DVec3 e2 = sub(c, a);
    const DVec3 direction = sub(q, p);
    const DVec3 h = cross(direction, e2);
    const double det = dot(e1, h);
    const double scale = length(e1) * length(e2) * length(direction);
    if (!(std::abs(det) > 1e-12 * scale)) {
        return false;  // parallel or degenerate; folds are caught by the angle check
    }
    const DVec3 s = sub(p, a);
    const double u = dot(s, h) / det;
    const DVec3 qv = cross(s, e1);
    const double v = dot(direction, qv) / det;
    const double t = dot(e2, qv) / det;
    constexpr double kInside = 1e-9;
    return u > kInside && v > kInside && u + v < 1 - kInside && t > kInside && t < 1 - kInside;
}

// Two triangles cross each other. Corners they share are not a crossing.
bool triangles_cross(const std::array<int, 3>& first, const std::array<DVec3, 3>& p,
                     const std::array<int, 3>& second, const std::array<DVec3, 3>& q) {
    int shared = 0;
    for (const int a : first) {
        for (const int b : second) {
            shared += a == b ? 1 : 0;
        }
    }
    if (shared >= 2) {
        return false;  // edge neighbors: only a fold can overlap, checked by angle
    }
    for (int edge = 0; edge < 3; ++edge) {
        const int from = first[static_cast<std::size_t>(edge)];
        const int to = first[static_cast<std::size_t>((edge + 1) % 3)];
        const bool touches = std::find(second.begin(), second.end(), from) != second.end() ||
                             std::find(second.begin(), second.end(), to) != second.end();
        if (!touches && segment_crosses_triangle(p[static_cast<std::size_t>(edge)],
                                                 p[static_cast<std::size_t>((edge + 1) % 3)], q[0], q[1],
                                                 q[2])) {
            return true;
        }
    }
    for (int edge = 0; edge < 3; ++edge) {
        const int from = second[static_cast<std::size_t>(edge)];
        const int to = second[static_cast<std::size_t>((edge + 1) % 3)];
        const bool touches = std::find(first.begin(), first.end(), from) != first.end() ||
                             std::find(first.begin(), first.end(), to) != first.end();
        if (!touches && segment_crosses_triangle(q[static_cast<std::size_t>(edge)],
                                                 q[static_cast<std::size_t>((edge + 1) % 3)], p[0], p[1],
                                                 p[2])) {
            return true;
        }
    }
    return false;
}

// A relaxed patch is used only when no triangle folds back over a neighbor
// (normals more than 135 degrees apart, the rim spike limit) and no triangle
// crosses another patch triangle or a face of the mesh. `removed` lists the
// rim spikes that will be deleted with this patch; they are ignored.
bool check_relaxed_patch(const PreparedLoop& loop, const std::vector<std::array<int, 3>>& patch,
                         const TriangleSoup& soup, const std::vector<int>& removed) {
    const int count = static_cast<int>(loop.ids.size());
    constexpr double kFold = 3.0 * kPi / 4.0;
    std::vector<DVec3> normals;
    normals.reserve(patch.size());
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> by_edge;
    for (std::size_t index = 0; index < patch.size(); ++index) {
        const std::array<int, 3>& t = patch[index];
        normals.push_back(triangle_normal(loop, t[0], t[1], t[2]));
        for (int corner = 0; corner < 3; ++corner) {
            const int a = t[static_cast<std::size_t>(corner)];
            const int b = t[static_cast<std::size_t>((corner + 1) % 3)];
            by_edge[undirected_edge_key(a, b)].push_back(index);
            const bool side = b == (a + 1) % count || a == (b + 1) % count;
            if (side) {
                const int low = (b == (a + 1) % count) ? a : b;
                if (dihedral_angle(normals.back(), loop.edge_normals[static_cast<std::size_t>(low)]) > kFold) {
                    return false;
                }
            }
        }
    }
    for (const auto& entry : by_edge) {
        if (entry.second.size() == 2 &&
            dihedral_angle(normals[entry.second[0]], normals[entry.second[1]]) > kFold) {
            return false;
        }
    }

    // Crossings. Corners are compared by vertex id so that patch and mesh
    // triangles sharing a rim vertex are recognized.
    const auto corners = [&](const std::array<int, 3>& t) {
        return std::array<int, 3>{loop.ids[static_cast<std::size_t>(t[0])], loop.ids[static_cast<std::size_t>(t[1])],
                                  loop.ids[static_cast<std::size_t>(t[2])]};
    };
    const auto points = [&](const std::array<int, 3>& t) {
        return std::array<DVec3, 3>{loop.points[static_cast<std::size_t>(t[0])],
                                    loop.points[static_cast<std::size_t>(t[1])],
                                    loop.points[static_cast<std::size_t>(t[2])]};
    };
    for (std::size_t first = 0; first < patch.size(); ++first) {
        for (std::size_t second = first + 1; second < patch.size(); ++second) {
            if (triangles_cross(corners(patch[first]), points(patch[first]), corners(patch[second]),
                                points(patch[second]))) {
                return false;
            }
        }
    }
    DVec3 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
              std::numeric_limits<double>::infinity()};
    DVec3 high{-low.x, -low.y, -low.z};
    for (const DVec3& point : loop.points) {
        low = DVec3{std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = DVec3{std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }
    const double pad = 1e-9 * std::max({1.0, high.x - low.x, high.y - low.y, high.z - low.z});
    for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
        if (std::find(removed.begin(), removed.end(), face) != removed.end()) {
            continue;
        }
        const std::array<int, 3>& ids = soup.faces[static_cast<std::size_t>(face)];
        std::array<DVec3, 3> q;
        DVec3 face_low = low;
        DVec3 face_high = high;
        for (int corner = 0; corner < 3; ++corner) {
            q[static_cast<std::size_t>(corner)] =
                to_dvec(soup.vertices[static_cast<std::size_t>(ids[static_cast<std::size_t>(corner)])]);
        }
        face_low = DVec3{std::min({q[0].x, q[1].x, q[2].x}), std::min({q[0].y, q[1].y, q[2].y}),
                         std::min({q[0].z, q[1].z, q[2].z})};
        face_high = DVec3{std::max({q[0].x, q[1].x, q[2].x}), std::max({q[0].y, q[1].y, q[2].y}),
                          std::max({q[0].z, q[1].z, q[2].z})};
        if (face_high.x < low.x - pad || face_low.x > high.x + pad || face_high.y < low.y - pad ||
            face_low.y > high.y + pad || face_high.z < low.z - pad || face_low.z > high.z + pad) {
            continue;
        }
        for (const std::array<int, 3>& t : patch) {
            if (triangles_cross(corners(t), points(t), ids, q)) {
                return false;
            }
        }
    }
    return true;
}

int largest_loop_index(const std::vector<HalfedgeMesh::BoundaryLoop>& loops) {
    int largest = 0;
    for (int index = 1; index < static_cast<int>(loops.size()); ++index) {
        if (loop_is_larger(loops[static_cast<std::size_t>(index)], loops[static_cast<std::size_t>(largest)])) {
            largest = index;
        }
    }
    return largest;
}

// --- Folded rim spikes ------------------------------------------------------

// A rim face is a spike only when it folds back over the face it hangs from:
// their normals differ by more than 135 degrees, so less than 45 degrees is
// left between the two faces. 0 is a flat continuation and 180 lies flat on
// top of the neighbor. The limit is above the sharpest edges of ordinary
// solids (cube 90, regular tetrahedron 109.5, equilateral prism 120), with
// margin for noise.
constexpr double kSpikeFoldCosine = -0.70710678118654752440;  // cos(135 degrees)

// A triangle whose height is below this fraction of its longest edge has no
// trustworthy normal: float32 rounding alone can flip it. It never counts as
// folded, so a flat needle-thin sliver is kept.
constexpr double kMinNormalHeightRatio = 1e-3;

// Unnormalized normal of a face. Returns false when it is not reliable.
bool reliable_face_normal(const TriangleSoup& soup, int face, DVec3& normal) {
    const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
    const DVec3 a = to_dvec(soup.vertices[static_cast<std::size_t>(corners[0])]);
    const DVec3 b = to_dvec(soup.vertices[static_cast<std::size_t>(corners[1])]);
    const DVec3 c = to_dvec(soup.vertices[static_cast<std::size_t>(corners[2])]);
    normal = cross(sub(b, a), sub(c, a));
    const double longest = std::max({length(sub(b, a)), length(sub(c, b)), length(sub(a, c))});
    // |normal| is longest * height.
    return length(normal) > kMinNormalHeightRatio * longest * longest;
}

bool folds_over(const DVec3& normal, const DVec3& neighbor) {
    return dot(normal, neighbor) < kSpikeFoldCosine * length(normal) * length(neighbor);
}

// Faces around the rim vertices of the loops that may lose spikes.
struct RimFaces {
    std::unordered_map<int, std::vector<int>> at_vertex;
    // Every edge with at least one rim endpoint.
    std::unordered_map<std::uint64_t, std::vector<int>> at_edge;
};

RimFaces collect_rim_faces(const TriangleSoup& soup, const std::unordered_set<int>& rim) {
    RimFaces result;
    for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (int corner = 0; corner < 3; ++corner) {
            const int vertex = corners[static_cast<std::size_t>(corner)];
            const int next = corners[static_cast<std::size_t>((corner + 1) % 3)];
            const bool on_rim = rim.count(vertex) != 0;
            if (on_rim) {
                result.at_vertex[vertex].push_back(face);
            }
            if (on_rim || rim.count(next) != 0) {
                result.at_edge[undirected_edge_key(vertex, next)].push_back(face);
            }
        }
    }
    return result;
}

// Take folded spikes off one loop, without touching the mesh, and return their
// faces. The tip of a spike has no other face, so both of its edges are on the
// loop, and dropping the spike replaces them with its base edge: the loop gets
// one edge shorter and nothing else changes. Repeats so that a spike folded
// onto another spike goes too, and stops at three edges.
//
// The face a spike hangs from must have another face attached, so two faces
// folded onto each other are both kept and a component is never used up.
std::vector<int> strip_folded_spikes(HalfedgeMesh::BoundaryLoop& loop, const TriangleSoup& soup,
                                     const RimFaces& rim) {
    std::vector<int> removed;
    const auto is_live = [&removed](int face) {
        return std::find(removed.begin(), removed.end(), face) == removed.end();
    };
    // The one live face on an edge other than `face`, or -1.
    const auto across = [&](int first, int second, int face) {
        for (const int other : rim.at_edge.at(undirected_edge_key(first, second))) {
            if (other != face && is_live(other)) {
                return other;
            }
        }
        return -1;
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t index = 0; index < loop.vertices.size() && loop.vertices.size() > 3; ++index) {
            const std::size_t count = loop.vertices.size();
            const std::size_t previous = (index + count - 1) % count;
            const int tip = loop.vertices[index];
            int spike = -1;
            int live_faces = 0;
            for (const int face : rim.at_vertex.at(tip)) {
                if (is_live(face)) {
                    spike = face;
                    ++live_faces;
                }
            }
            if (live_faces != 1) {
                continue;
            }
            const int left = loop.vertices[previous];
            const int right = loop.vertices[(index + 1) % count];
            const int base = across(left, right, spike);
            if (base < 0) {
                continue;
            }
            int base_neighbors = 0;
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(base)];
            for (int corner = 0; corner < 3; ++corner) {
                const int from = corners[static_cast<std::size_t>(corner)];
                const int to = corners[static_cast<std::size_t>((corner + 1) % 3)];
                base_neighbors += across(from, to, base) >= 0 ? 1 : 0;
            }
            DVec3 spike_normal;
            DVec3 base_normal;
            if (base_neighbors < 2 || !reliable_face_normal(soup, spike, spike_normal) ||
                !reliable_face_normal(soup, base, base_normal) ||
                !folds_over(spike_normal, base_normal)) {
                continue;
            }
            removed.push_back(spike);
            const double size = length(base_normal);
            loop.neighbor_normals[previous] =
                Vec3{base_normal.x / size, base_normal.y / size, base_normal.z / size};
            const auto offset = static_cast<std::ptrdiff_t>(index);
            loop.vertices.erase(loop.vertices.begin() + offset);
            loop.neighbor_normals.erase(loop.neighbor_normals.begin() + offset);
            changed = true;
            break;
        }
    }
    return removed;
}

void skip_loop(RepairReport& report, int edge_count, const char* reason) {
    SkippedBoundary skipped;
    skipped.edge_count = edge_count;
    skipped.reason = reason;
    report.skipped.push_back(std::move(skipped));
}


// --- Duplicate points -------------------------------------------------------
//
// Vertices are clustered with union-find. Exact duplicates share a position
// bit for bit (with -0 treated as +0, matching from_soup's weld); near
// duplicates lie within epsilon. Clustering is transitive: a chain of
// within-epsilon steps forms one cluster even when its ends are farther
// than epsilon apart. That is the usual weld behaviour, and it is why a
// large epsilon can collapse a thin feature through a chain of points.

void require_valid_epsilon(double epsilon) {
    if (!std::isfinite(epsilon) || epsilon < 0) {
        throw std::invalid_argument("duplicate-point epsilon must be finite and non-negative");
    }
}

std::uint64_t position_bits(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    if (bits == 0x8000000000000000ULL) {
        bits = 0;
    }
    return bits;
}

struct PositionHash {
    std::size_t operator()(const Vec3& value) const noexcept {
        std::size_t hash = std::hash<std::uint64_t>{}(position_bits(value.x));
        hash ^= std::hash<std::uint64_t>{}(position_bits(value.y)) + 0x9e3779b97f4a7c15ULL +
                (hash << 6) + (hash >> 2);
        hash ^= std::hash<std::uint64_t>{}(position_bits(value.z)) + 0x9e3779b97f4a7c15ULL +
                (hash << 6) + (hash >> 2);
        return hash;
    }
};

struct PositionEqual {
    bool operator()(const Vec3& a, const Vec3& b) const noexcept {
        return position_bits(a.x) == position_bits(b.x) &&
               position_bits(a.y) == position_bits(b.y) &&
               position_bits(a.z) == position_bits(b.z);
    }
};

class UnionFind {
public:
    explicit UnionFind(int count) : parent_(static_cast<std::size_t>(count)) {
        for (int index = 0; index < count; ++index) {
            parent_[static_cast<std::size_t>(index)] = index;
        }
    }

    int find(int index) {
        int root = index;
        while (parent_[static_cast<std::size_t>(root)] != root) {
            parent_[static_cast<std::size_t>(root)] =
                parent_[static_cast<std::size_t>(parent_[static_cast<std::size_t>(root)])];
            root = parent_[static_cast<std::size_t>(root)];
        }
        return root;
    }

    void unite(int a, int b) {
        const int root_a = find(a);
        const int root_b = find(b);
        if (root_a != root_b) {
            parent_[static_cast<std::size_t>(std::max(root_a, root_b))] = std::min(root_a, root_b);
        }
    }

private:
    std::vector<int> parent_;
};

// Vertices grouped by exact position. Ids are given in order of first use, so
// a lower id always means a lower first vertex.
struct ExactPositions {
    std::vector<int> id;     // per vertex
    std::vector<int> first;  // per id, the lowest vertex index there
};

ExactPositions group_exact_positions(const std::vector<Vec3>& positions) {
    ExactPositions groups;
    groups.id.reserve(positions.size());
    std::unordered_map<Vec3, int, PositionHash, PositionEqual> ids;
    ids.reserve(positions.size() * 2 + 1);
    for (std::size_t index = 0; index < positions.size(); ++index) {
        const auto inserted =
            ids.emplace(positions[index], static_cast<int>(groups.first.size()));
        if (inserted.second) {
            groups.first.push_back(static_cast<int>(index));
        }
        groups.id.push_back(inserted.first->second);
    }
    return groups;
}

struct VertexClusters {
    // representative[i] is the lowest vertex index in i's cluster.
    std::vector<int> representative;
    int cluster_count = 0;
};

struct GridCell {
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::int64_t z = 0;
    bool operator==(const GridCell& other) const noexcept {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct GridCellHash {
    std::size_t operator()(const GridCell& cell) const noexcept {
        std::size_t hash = std::hash<std::int64_t>{}(cell.x);
        hash ^= std::hash<std::int64_t>{}(cell.y) + 0x9e3779b97f4a7c15ULL + (hash << 6) +
                (hash >> 2);
        hash ^= std::hash<std::int64_t>{}(cell.z) + 0x9e3779b97f4a7c15ULL + (hash << 6) +
                (hash >> 2);
        return hash;
    }
};

bool within_epsilon(double dx, double dy, double dz, double epsilon) {
    // Scaled first, so squaring a tiny or huge distance cannot under- or
    // overflow.
    dx /= epsilon;
    dy /= epsilon;
    dz /= epsilon;
    return dx * dx + dy * dy + dz * dz <= 1;
}

// Join points within epsilon (> 0) of each other. The points must be distinct
// positions; many copies of one position would otherwise be compared pairwise.
//
// The grid cell is at least epsilon wide, so only the 27 neighboring cells can
// hold a match. Each cell is split into 8 subcells. A subcell is small enough
// that all points in it are within epsilon, so they are one cluster without
// comparing them, and a point needs only one match in each subcell nearby.
// That keeps many distinct points inside one epsilon (a mesh in an unexpected
// unit) from turning quadratic.
void unite_near_points(const std::vector<Vec3>& points, double epsilon, UnionFind& clusters) {
    double max_abs = 0;
    for (const Vec3& point : points) {
        max_abs = std::max({max_abs, std::abs(point.x), std::abs(point.y), std::abs(point.z)});
    }
    // Just under epsilon / sqrt(3), so the subcell diagonal is below epsilon.
    double side = 0.57 * epsilon;
    // Widened when coordinates are huge next to epsilon, which keeps cell
    // indices exactly representable. A subcell can then be wider than epsilon,
    // and its points have to be compared.
    bool subcell_is_cluster = true;
    const double widest_needed = max_abs * 0x1p-40;
    while (side < widest_needed) {
        side *= 2;
        subcell_is_cluster = false;
    }

    struct Subcell {
        int octant = 0;
        int next_subcell = -1;  // in the same cell
        int first_point = -1;
        Vec3 low;
        Vec3 high;
    };
    std::vector<Subcell> subcells;
    std::vector<int> next_point(points.size(), -1);  // in the same subcell
    std::unordered_map<GridCell, int, GridCellHash> first_subcell;
    first_subcell.reserve(points.size() * 2 + 1);

    for (int index = 0; index < static_cast<int>(points.size()); ++index) {
        const Vec3& point = points[static_cast<std::size_t>(index)];
        GridCell home;
        int octant = 0;
        const auto split = [&octant, side](double value, int bit) {
            const std::int64_t fine = static_cast<std::int64_t>(std::floor(value / side));
            const std::int64_t odd = fine & 1;
            octant |= static_cast<int>(odd) << bit;
            return (fine - odd) / 2;
        };
        home.x = split(point.x, 0);
        home.y = split(point.y, 1);
        home.z = split(point.z, 2);

        int own_subcell = -1;
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                for (std::int64_t dz = -1; dz <= 1; ++dz) {
                    const auto found =
                        first_subcell.find(GridCell{home.x + dx, home.y + dy, home.z + dz});
                    if (found == first_subcell.end()) {
                        continue;
                    }
                    const bool own_cell = dx == 0 && dy == 0 && dz == 0;
                    for (int at = found->second; at >= 0;
                         at = subcells[static_cast<std::size_t>(at)].next_subcell) {
                        const Subcell& subcell = subcells[static_cast<std::size_t>(at)];
                        if (own_cell && subcell.octant == octant) {
                            own_subcell = at;
                            if (subcell_is_cluster) {
                                clusters.unite(index, subcell.first_point);
                                continue;
                            }
                        }
                        if (subcell_is_cluster &&
                            clusters.find(index) == clusters.find(subcell.first_point)) {
                            continue;
                        }
                        const auto gap = [](double value, double low, double high) {
                            return std::max({low - value, value - high, 0.0});
                        };
                        if (!within_epsilon(gap(point.x, subcell.low.x, subcell.high.x),
                                            gap(point.y, subcell.low.y, subcell.high.y),
                                            gap(point.z, subcell.low.z, subcell.high.z),
                                            epsilon)) {
                            continue;
                        }
                        for (int other = subcell.first_point; other >= 0;
                             other = next_point[static_cast<std::size_t>(other)]) {
                            const Vec3& candidate = points[static_cast<std::size_t>(other)];
                            if (within_epsilon(point.x - candidate.x, point.y - candidate.y,
                                               point.z - candidate.z, epsilon)) {
                                clusters.unite(index, other);
                                if (subcell_is_cluster) {
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (own_subcell < 0) {
            const auto inserted = first_subcell.emplace(home, -1).first;
            Subcell created;
            created.octant = octant;
            created.next_subcell = inserted->second;
            created.first_point = index;
            created.low = point;
            created.high = point;
            inserted->second = static_cast<int>(subcells.size());
            subcells.push_back(created);
        } else {
            Subcell& subcell = subcells[static_cast<std::size_t>(own_subcell)];
            next_point[static_cast<std::size_t>(index)] = subcell.first_point;
            subcell.first_point = index;
            subcell.low = Vec3{std::min(subcell.low.x, point.x), std::min(subcell.low.y, point.y),
                               std::min(subcell.low.z, point.z)};
            subcell.high = Vec3{std::max(subcell.high.x, point.x),
                                std::max(subcell.high.y, point.y),
                                std::max(subcell.high.z, point.z)};
        }
    }
}

// Cluster vertices whose distance is at most epsilon (exact positions when
// epsilon is 0). Copies of one position are collapsed first and enter the grid
// search as a single point.
VertexClusters cluster_vertices(const std::vector<Vec3>& positions, const ExactPositions& exact,
                                double epsilon) {
    UnionFind clusters(static_cast<int>(exact.first.size()));
    if (epsilon > 0) {
        std::vector<Vec3> points;
        points.reserve(exact.first.size());
        for (const int vertex : exact.first) {
            points.push_back(positions[static_cast<std::size_t>(vertex)]);
        }
        unite_near_points(points, epsilon, clusters);
    }
    VertexClusters result;
    result.representative.reserve(positions.size());
    for (std::size_t index = 0; index < positions.size(); ++index) {
        // UnionFind::unite always parents the larger root under the smaller,
        // so each root is the lowest id, and with it the lowest vertex, in its
        // cluster.
        const int representative =
            exact.first[static_cast<std::size_t>(clusters.find(exact.id[index]))];
        result.representative.push_back(representative);
        if (representative == static_cast<int>(index)) {
            ++result.cluster_count;
        }
    }
    return result;
}

double median_edge_length(const TriangleSoup& soup) {
    std::vector<double> lengths;
    lengths.reserve(soup.faces.size() * 3);
    for (const std::array<int, 3>& face : soup.faces) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const Vec3& a = soup.vertices[static_cast<std::size_t>(face[corner])];
            const Vec3& b = soup.vertices[static_cast<std::size_t>(face[(corner + 1) % 3])];
            const double size = std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
            // An edge between two copies of one position says nothing about
            // the scale of the mesh.
            if (size > 0 && std::isfinite(size)) {
                lengths.push_back(size);
            }
        }
    }
    if (lengths.empty()) {
        return 0;
    }
    const auto middle = lengths.begin() + static_cast<std::ptrdiff_t>(lengths.size() / 2);
    std::nth_element(lengths.begin(), middle, lengths.end());
    return *middle;
}

std::string short_number(double value) {
    std::ostringstream out;
    out << std::setprecision(3) << value;
    return out.str();
}

struct TripleHash {
    std::size_t operator()(const std::array<int, 3>& face) const noexcept {
        std::size_t hash = std::hash<int>{}(face[0]);
        hash ^= std::hash<int>{}(face[1]) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
        hash ^= std::hash<int>{}(face[2]) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
        return hash;
    }
};

// Drop faces that repeat an earlier one: same vertices, same facing. A face
// with the opposite facing is not a repeat and stays; see
// weld_duplicate_points in repair.hpp. The other faces keep their order.
void drop_repeated_faces(std::vector<std::array<int, 3>>& faces, RepairReport& report) {
    // Rotated so the lowest vertex comes first, equal faces compare equal and
    // opposite ones differ only by swapping the last two vertices.
    std::unordered_set<std::array<int, 3>, TripleHash> seen;
    seen.reserve(faces.size() * 2 + 1);
    std::size_t kept = 0;
    for (const std::array<int, 3> face : faces) {
        std::array<int, 3> key = face;
        std::rotate(key.begin(), std::min_element(key.begin(), key.end()), key.end());
        if (!seen.insert(key).second) {
            ++report.duplicate_faces_removed;
            continue;
        }
        if (seen.count({key[0], key[2], key[1]}) != 0) {
            ++report.opposite_face_pairs_kept;
        }
        faces[kept++] = face;
    }
    faces.resize(kept);
}

// Connected components as lists of face indices, in order of each
// component's lowest face index. Faces are joined when they share an
// (undirected) edge, including non-manifold edges; faces that meet only at
// a vertex are separate components. This mirrors HalfedgeMesh::component_count
// but returns the faces instead of only the count, so removal does not have
// to compute the grouping twice.
std::vector<std::vector<int>> component_faces(const HalfedgeMesh& mesh) {
    const TriangleSoup soup = mesh.to_soup();
    const int face_count = static_cast<int>(soup.faces.size());
    std::vector<std::vector<int>> components;
    if (face_count == 0) {
        return components;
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
    std::unordered_map<std::uint64_t, int> edge_first_face;
    for (int face = 0; face < face_count; ++face) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (int corner = 0; corner < 3; ++corner) {
            const int first = corners[static_cast<std::size_t>(corner)];
            const int second = corners[static_cast<std::size_t>((corner + 1) % 3)];
            const int low = std::min(first, second);
            const int high = std::max(first, second);
            const std::uint64_t key =
                (static_cast<std::uint64_t>(static_cast<std::uint32_t>(low)) << 32) |
                static_cast<std::uint32_t>(high);
            const auto found = edge_first_face.find(key);
            if (found == edge_first_face.end()) {
                edge_first_face.emplace(key, face);
                continue;
            }
            const int root = find_root(found->second);
            const int other = find_root(face);
            if (other != root) {
                parent[static_cast<std::size_t>(other)] = root;
            }
        }
    }
    std::unordered_map<int, std::size_t> root_to_component;
    for (int face = 0; face < face_count; ++face) {
        const int root = find_root(face);
        const auto found = root_to_component.find(root);
        if (found == root_to_component.end()) {
            const std::size_t index = components.size();
            root_to_component.emplace(root, index);
            components.push_back({face});
        } else {
            components[found->second].push_back(face);
        }
    }
    return components;
}

// --- Holes and outer boundaries ---------------------------------------------

// Reasons for leaving a loop open because of where it sits in its component.
constexpr const char* kOuterBoundaryReason = "boundary is the outer boundary of an open surface";
constexpr const char* kUncertainOpeningReason = "large opening beside a broken outer boundary";

// The largest boundary of a component is its outer boundary when closing it
// would take more than a quarter of the area of everything else, and a hole
// otherwise. For a sphere with one round opening the limit is a cap of 60
// degrees around its axis. A flat piece is at 1, a hemisphere at 0.5, and a
// cube without one side at 0.2.
constexpr double kMaxHoleAreaRatio = 0.25;

// Boundary edges of one component that hang together through shared vertices.
// Non-manifold edges join a group too: they interrupt the boundary walk, so a
// broken outer boundary gives no loop at all, but it is still one group here.
struct BoundaryGroup {
    int component = -1;
    std::vector<std::pair<int, int>> edges;  // edges with exactly one face
    bool broken = false;                     // contains a non-manifold edge
    double extent = 0;                       // diagonal of the bounding box
    double perimeter = 0;
    double area = 0;  // cone from the centroid of the edges
};

double triangle_area(const DVec3& a, const DVec3& b, const DVec3& c) {
    return 0.5 * length(cross(sub(b, a), sub(c, a)));
}

// Extent, perimeter and opening area. A cone from the centroid measures the
// opening better than the enclosed vector area, which cancels out on a
// boundary that curls around the piece and would make it look closed.
void measure_boundary_group(BoundaryGroup& group, const std::vector<Vec3>& positions) {
    const auto at = [&positions](int vertex) {
        return to_dvec(positions[static_cast<std::size_t>(vertex)]);
    };
    DVec3 low = at(group.edges.front().first);
    DVec3 high = low;
    DVec3 weighted;
    for (const std::pair<int, int>& edge : group.edges) {
        const DVec3 a = at(edge.first);
        const DVec3 b = at(edge.second);
        for (const DVec3& point : {a, b}) {
            low = DVec3{std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
            high = DVec3{std::max(high.x, point.x), std::max(high.y, point.y),
                         std::max(high.z, point.z)};
        }
        const double size = length(sub(b, a));
        group.perimeter += size;
        weighted.x += size * 0.5 * (a.x + b.x);
        weighted.y += size * 0.5 * (a.y + b.y);
        weighted.z += size * 0.5 * (a.z + b.z);
    }
    group.extent = length(sub(high, low));
    if (group.perimeter > 0) {
        const DVec3 center{weighted.x / group.perimeter, weighted.y / group.perimeter,
                           weighted.z / group.perimeter};
        for (const std::pair<int, int>& edge : group.edges) {
            group.area += triangle_area(center, at(edge.first), at(edge.second));
        }
    }
}

bool group_is_larger(const BoundaryGroup& left, const BoundaryGroup& right) {
    if (left.extent != right.extent) {
        return left.extent > right.extent;
    }
    return left.perimeter > right.perimeter;
}

// For each loop, the reason to keep it open as (possibly) the outer boundary
// of its component, or null when it is a hole.
std::vector<const char*> find_outer_boundaries(const HalfedgeMesh& mesh, const TriangleSoup& soup,
                                               const std::vector<HalfedgeMesh::BoundaryLoop>& loops) {
    const std::vector<std::vector<int>> components = component_faces(mesh);
    std::vector<int> face_component(soup.faces.size(), -1);
    std::vector<double> surface(components.size(), 0);
    for (std::size_t component = 0; component < components.size(); ++component) {
        for (const int face : components[component]) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            face_component[static_cast<std::size_t>(face)] = static_cast<int>(component);
            surface[component] +=
                triangle_area(to_dvec(soup.vertices[static_cast<std::size_t>(corners[0])]),
                              to_dvec(soup.vertices[static_cast<std::size_t>(corners[1])]),
                              to_dvec(soup.vertices[static_cast<std::size_t>(corners[2])]));
        }
    }

    // Edges in face order, so nothing below depends on hash order.
    struct EdgeUse {
        int from = -1;
        int to = -1;
        int component = -1;
        int faces = 0;
        bool non_manifold = false;
    };
    std::vector<EdgeUse> edges;
    std::unordered_map<std::uint64_t, std::size_t> edge_index;
    edge_index.reserve(soup.faces.size() * 2);
    for (std::size_t face = 0; face < soup.faces.size(); ++face) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int from = soup.faces[face][corner];
            const int to = soup.faces[face][(corner + 1) % 3];
            const auto found = edge_index.emplace(undirected_edge_key(from, to), edges.size());
            if (found.second) {
                edges.push_back(EdgeUse{from, to, face_component[face], 1, false});
                continue;
            }
            EdgeUse& edge = edges[found.first->second];
            ++edge.faces;
            // A third face, or a second one running the same way.
            edge.non_manifold = edge.non_manifold || edge.faces > 2 || edge.from == from;
        }
    }

    // Join the edges of a component that meet at a vertex. Two components can
    // touch at a vertex and must stay apart, so the component is in the key.
    std::vector<std::size_t> parent(edges.size());
    for (std::size_t index = 0; index < parent.size(); ++index) {
        parent[index] = index;
    }
    const auto find_root = [&parent](std::size_t index) {
        while (parent[index] != index) {
            parent[index] = parent[parent[index]];
            index = parent[index];
        }
        return index;
    };
    std::unordered_map<std::uint64_t, std::size_t> edge_at_vertex;
    const auto vertex_key = [](int component, int vertex) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(component)) << 32) |
               static_cast<std::uint32_t>(vertex);
    };
    for (std::size_t index = 0; index < edges.size(); ++index) {
        const EdgeUse& edge = edges[index];
        if (edge.faces == 2 && !edge.non_manifold) {
            continue;
        }
        for (const int vertex : {edge.from, edge.to}) {
            const auto found = edge_at_vertex.emplace(vertex_key(edge.component, vertex), index);
            if (!found.second) {
                parent[find_root(index)] = find_root(found.first->second);
            }
        }
    }
    std::vector<BoundaryGroup> groups;
    std::unordered_map<std::size_t, std::size_t> group_of_root;
    for (std::size_t index = 0; index < edges.size(); ++index) {
        const EdgeUse& edge = edges[index];
        if (edge.faces == 2 && !edge.non_manifold) {
            continue;
        }
        const auto found = group_of_root.emplace(find_root(index), groups.size());
        if (found.second) {
            groups.emplace_back();
            groups.back().component = edge.component;
        }
        BoundaryGroup& group = groups[found.first->second];
        if (edge.non_manifold) {
            group.broken = true;
        } else {
            group.edges.emplace_back(edge.from, edge.to);
        }
    }

    // The largest group of each component, by size in space. The number of
    // edges says nothing: a finely sampled hole can have more edges than the
    // boundary around it. In a flat piece the boundary around everything
    // always has the largest extent, however jagged a hole is.
    std::vector<int> largest(components.size(), -1);
    std::vector<double> openings(components.size(), 0);
    for (std::size_t index = 0; index < groups.size(); ++index) {
        BoundaryGroup& group = groups[index];
        if (group.edges.empty()) {
            continue;
        }
        measure_boundary_group(group, soup.vertices);
        const auto component = static_cast<std::size_t>(group.component);
        openings[component] += group.area;
        if (largest[component] < 0 ||
            group_is_larger(group, groups[static_cast<std::size_t>(largest[component])])) {
            largest[component] = static_cast<int>(index);
        }
    }

    std::vector<const char*> result(loops.size(), nullptr);
    for (std::size_t index = 0; index < loops.size(); ++index) {
        const std::vector<int>& vertices = loops[index].vertices;
        if (loops[index].nonmanifold_edge || loops[index].nonmanifold_vertex || vertices.size() < 2) {
            continue;  // Skipped anyway.
        }
        const std::size_t edge = edge_index.at(undirected_edge_key(vertices[0], vertices[1]));
        const std::size_t group_index = group_of_root.at(find_root(edge));
        const BoundaryGroup& group = groups[group_index];
        const auto component = static_cast<std::size_t>(group.component);
        const auto outer = static_cast<std::size_t>(largest[component]);
        const bool is_largest = outer == group_index;
        if (!is_largest && !groups[outer].broken) {
            continue;  // A hole: a larger boundary surrounds the piece.
        }
        // Everything else: the surface, and the other openings closed. That
        // sum hardly changes when those holes are filled, so another run
        // comes to the same answer. Written so that a value that is not a
        // number keeps the loop open.
        const double rest = surface[component] + (openings[component] - group.area);
        if (!(group.area <= kMaxHoleAreaRatio * rest)) {
            result[index] = is_largest ? kOuterBoundaryReason : kUncertainOpeningReason;
        }
    }
    return result;
}

struct UndirectedEdgeUse {
    int low = -1;
    int high = -1;
    int faces[2] = {-1, -1};
    int directions[2] = {0, 0};
    int count = 0;
    // Manifold means exactly two incident faces using the edge in opposite
    // directions. Same-direction pairs and three-or-more faces are not.
    bool manifold() const { return count == 2 && directions[0] != directions[1]; }
};

// One vertex-splitting pass. At each vertex, incident faces are partitioned
// into umbrellas linked only by manifold edges incident to that vertex; a
// non-manifold edge never links faces, so its faces (and the faces around a
// pinched vertex) end up in different umbrellas, each getting its own copy
// of the vertex. Returns false when every vertex already has a single
// umbrella, so there is nothing to split. Distinct faces that share a
// non-manifold edge cannot share any other edge incident to the same
// endpoint (sharing two vertices would make them the same triangle), so a
// split at either endpoint separates them; a bridging face can link them
// at one endpoint, which is why the caller repeats the pass while it makes
// progress.
bool split_non_manifold_vertices(HalfedgeMesh& mesh) {
    const TriangleSoup soup = mesh.to_soup();
    const int face_count = static_cast<int>(soup.faces.size());
    if (face_count == 0) {
        return false;
    }
    const int vertex_count = static_cast<int>(soup.vertices.size());

    std::unordered_map<std::uint64_t, UndirectedEdgeUse> edges;
    for (int face = 0; face < face_count; ++face) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (int corner = 0; corner < 3; ++corner) {
            const int first = corners[static_cast<std::size_t>(corner)];
            const int second = corners[static_cast<std::size_t>((corner + 1) % 3)];
            const int low = std::min(first, second);
            const int high = std::max(first, second);
            const std::uint64_t key =
                (static_cast<std::uint64_t>(static_cast<std::uint32_t>(low)) << 32) |
                static_cast<std::uint32_t>(high);
            UndirectedEdgeUse& use = edges[key];
            use.low = low;
            use.high = high;
            if (use.count < 2) {
                use.faces[use.count] = face;
                use.directions[use.count] = first == low ? 1 : -1;
            }
            ++use.count;
        }
    }

    std::vector<std::vector<int>> incident(static_cast<std::size_t>(vertex_count));
    for (int face = 0; face < face_count; ++face) {
        for (const int vertex : soup.faces[static_cast<std::size_t>(face)]) {
            incident[static_cast<std::size_t>(vertex)].push_back(face);
        }
    }

    // Manifold edges by endpoint, so each vertex below visits only its own
    // edges. Scanning every edge at every vertex is quadratic in mesh size.
    // The pointers stay valid: `edges` is not modified after this.
    std::vector<std::vector<const UndirectedEdgeUse*>> manifold_edges(
        static_cast<std::size_t>(vertex_count));
    for (const auto& entry : edges) {
        const UndirectedEdgeUse& use = entry.second;
        if (use.manifold()) {
            manifold_edges[static_cast<std::size_t>(use.low)].push_back(&use);
            manifold_edges[static_cast<std::size_t>(use.high)].push_back(&use);
        }
    }

    // face_vertex_new[face][corner] is the new vertex index for that corner.
    std::vector<std::array<int, 3>> face_vertex_new(static_cast<std::size_t>(face_count));
    TriangleSoup rebuilt;
    bool split_anything = false;
    for (int vertex = 0; vertex < vertex_count; ++vertex) {
        const std::vector<int>& faces_here = incident[static_cast<std::size_t>(vertex)];
        if (faces_here.empty()) {
            // Unreferenced vertex: keep one copy so the vertex count only
            // grows by splits, never shrinks.
            rebuilt.vertices.push_back(soup.vertices[static_cast<std::size_t>(vertex)]);
            continue;
        }
        std::unordered_map<int, int> local_index;
        for (std::size_t index = 0; index < faces_here.size(); ++index) {
            local_index.emplace(faces_here[index], static_cast<int>(index));
        }
        std::vector<int> parent(faces_here.size());
        for (std::size_t index = 0; index < parent.size(); ++index) {
            parent[index] = static_cast<int>(index);
        }
        auto find_root = [&parent](int node) {
            int root = node;
            while (parent[static_cast<std::size_t>(root)] != root) {
                parent[static_cast<std::size_t>(root)] =
                    parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(root)])];
                root = parent[static_cast<std::size_t>(root)];
            }
            return root;
        };
        for (const UndirectedEdgeUse* use : manifold_edges[static_cast<std::size_t>(vertex)]) {
            const int left = local_index.at(use->faces[0]);
            const int right = local_index.at(use->faces[1]);
            const int left_root = find_root(left);
            const int right_root = find_root(right);
            if (left_root != right_root) {
                parent[static_cast<std::size_t>(left_root)] = right_root;
            }
        }
        // One copy per umbrella, in order of first appearance (faces are in
        // face order, so this is deterministic).
        std::unordered_map<int, int> root_to_new;
        for (const int face : faces_here) {
            const int root = find_root(local_index.at(face));
            const auto found = root_to_new.find(root);
            if (found != root_to_new.end()) {
                continue;
            }
            root_to_new.emplace(root, static_cast<int>(rebuilt.vertices.size()));
            rebuilt.vertices.push_back(soup.vertices[static_cast<std::size_t>(vertex)]);
        }
        if (root_to_new.size() > 1) {
            split_anything = true;
        }
        for (const int face : faces_here) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (int corner = 0; corner < 3; ++corner) {
                if (corners[static_cast<std::size_t>(corner)] != vertex) {
                    continue;
                }
                const int root = find_root(local_index.at(face));
                face_vertex_new[static_cast<std::size_t>(face)][static_cast<std::size_t>(corner)] =
                    root_to_new.at(root);
            }
        }
    }
    if (!split_anything) {
        return false;
    }
    rebuilt.faces = std::move(face_vertex_new);
    const int skipped = mesh.skipped_degenerate_face_count();
    mesh = HalfedgeMesh::from_soup(rebuilt, false, skipped);
    return true;
}

// --- Thin strips at the outer edge --------------------------------------
//
// A scan's open edge can end in a narrow, curled tongue of faces with a slit
// behind it. The slit is a hole that no clean patch can close. Removing the
// tongue joins the slit to the outer boundary instead.

// A strip is at most this many edges wide: every corner of a removed face
// is within this many edges of the hole and of the outer boundary.
constexpr int kEdgeStripHops = 3;

bool same_position(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// Index in `loops` of the loop that has `size` vertices and contains
// `first`, or -1.
int find_loop_at(const std::vector<HalfedgeMesh::BoundaryLoop>& loops, const TriangleSoup& soup,
                 const Vec3& first, std::size_t size) {
    for (int index = 0; index < static_cast<int>(loops.size()); ++index) {
        const HalfedgeMesh::BoundaryLoop& loop = loops[static_cast<std::size_t>(index)];
        if (loop.vertices.size() != size) {
            continue;
        }
        for (const int vertex : loop.vertices) {
            if (same_position(soup.vertices[static_cast<std::size_t>(vertex)], first)) {
                return index;
            }
        }
    }
    return -1;
}

int flagged_loop_count(const std::vector<HalfedgeMesh::BoundaryLoop>& loops) {
    int count = 0;
    for (const HalfedgeMesh::BoundaryLoop& loop : loops) {
        count += loop.nonmanifold_edge || loop.nonmanifold_vertex ? 1 : 0;
    }
    return count;
}

// Try to open hole `hole` into outer boundary `outer` (indices in `loops`,
// the loops of `mesh`) by removing the strip of faces between them. On
// success the mesh is replaced and the strip is described in `strip`.
bool remove_edge_strip(HalfedgeMesh& mesh, const std::vector<HalfedgeMesh::BoundaryLoop>& loops,
                       int hole, int outer, EdgeStrip& strip) {
    const TriangleSoup soup = mesh.to_soup();
    const HalfedgeMesh::BoundaryLoop& hole_loop = loops[static_cast<std::size_t>(hole)];
    const HalfedgeMesh::BoundaryLoop& outer_loop = loops[static_cast<std::size_t>(outer)];
    const auto point = [&soup](int vertex) { return to_dvec(soup.vertices[static_cast<std::size_t>(vertex)]); };
    const std::size_t hole_count = hole_loop.vertices.size();

    // Hop distance (along edges) from each loop, up to kEdgeStripHops.
    std::vector<std::vector<int>> neighbors(soup.vertices.size());
    for (const std::array<int, 3>& face : soup.faces) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            neighbors[static_cast<std::size_t>(face[corner])].push_back(face[(corner + 1) % 3]);
            neighbors[static_cast<std::size_t>(face[(corner + 1) % 3])].push_back(face[corner]);
        }
    }
    const auto hops_from = [&](const std::vector<int>& start) {
        std::unordered_map<int, int> distance;
        std::vector<int> frontier;
        for (const int vertex : start) {
            if (distance.emplace(vertex, 0).second) {
                frontier.push_back(vertex);
            }
        }
        for (int hop = 1; hop <= kEdgeStripHops && !frontier.empty(); ++hop) {
            std::vector<int> next;
            for (const int vertex : frontier) {
                for (const int other : neighbors[static_cast<std::size_t>(vertex)]) {
                    if (distance.emplace(other, hop).second) {
                        next.push_back(other);
                    }
                }
            }
            frontier.swap(next);
        }
        return distance;
    };
    const std::unordered_map<int, int> from_hole = hops_from(hole_loop.vertices);
    const std::unordered_map<int, int> from_outer = hops_from(outer_loop.vertices);
    // A corner is between the two loops when a path of at most `width`
    // edges runs from the hole through it to the outer boundary.
    const auto between = [&](int vertex, int width) {
        const auto hole_hops = from_hole.find(vertex);
        const auto outer_hops = from_outer.find(vertex);
        return hole_hops != from_hole.end() && outer_hops != from_outer.end() &&
               hole_hops->second + outer_hops->second <= width;
    };

    // Try the narrowest strip first, so no more of the scan is removed
    // than needed.
    for (int width = 1; width <= kEdgeStripHops; ++width) {
        // Candidate faces, and the strip reached from the hole through shared edges.
        std::unordered_set<int> hole_vertices(hole_loop.vertices.begin(), hole_loop.vertices.end());
        std::unordered_set<int> outer_vertices(outer_loop.vertices.begin(), outer_loop.vertices.end());
        std::unordered_map<std::uint64_t, std::vector<int>> candidates_at_edge;
        std::vector<int> seeds;
        for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            if (!between(corners[0], width) || !between(corners[1], width) || !between(corners[2], width)) {
                continue;
            }
            bool on_hole = false;
            for (std::size_t corner = 0; corner < 3; ++corner) {
                on_hole = on_hole || hole_vertices.count(corners[corner]) != 0;
                candidates_at_edge[undirected_edge_key(corners[corner], corners[(corner + 1) % 3])].push_back(face);
            }
            if (on_hole) {
                seeds.push_back(face);
            }
        }
        const int max_faces = std::max(16, 4 * static_cast<int>(hole_count));
        std::unordered_set<int> chosen(seeds.begin(), seeds.end());
        std::vector<int> stack(seeds.begin(), seeds.end());
        while (!stack.empty() && static_cast<int>(chosen.size()) <= max_faces) {
            const int face = stack.back();
            stack.pop_back();
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (std::size_t corner = 0; corner < 3; ++corner) {
                for (const int other : candidates_at_edge[undirected_edge_key(corners[corner], corners[(corner + 1) % 3])]) {
                    if (chosen.insert(other).second) {
                        stack.push_back(other);
                    }
                }
            }
        }
        if (chosen.empty() || static_cast<int>(chosen.size()) > max_faces) {
            continue;
        }
        bool touches_outer = false;
        for (const int face : chosen) {
            for (const int vertex : soup.faces[static_cast<std::size_t>(face)]) {
                touches_outer = touches_outer || outer_vertices.count(vertex) != 0;
            }
        }
        if (!touches_outer) {
            continue;
        }

        // Rebuild without the strip. Corners left without a face are dropped;
        // vertices that were already unused stay.
        std::vector<bool> used_before(soup.vertices.size(), false);
        std::vector<bool> used_after(soup.vertices.size(), false);
        for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
            for (const int vertex : soup.faces[static_cast<std::size_t>(face)]) {
                used_before[static_cast<std::size_t>(vertex)] = true;
                if (chosen.count(face) == 0) {
                    used_after[static_cast<std::size_t>(vertex)] = true;
                }
            }
        }
        TriangleSoup kept;
        std::vector<int> remap(soup.vertices.size(), -1);
        for (std::size_t vertex = 0; vertex < soup.vertices.size(); ++vertex) {
            if (used_before[vertex] && !used_after[vertex]) {
                continue;
            }
            remap[vertex] = static_cast<int>(kept.vertices.size());
            kept.vertices.push_back(soup.vertices[vertex]);
        }
        std::array<double, 3> box_min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
                                      std::numeric_limits<double>::infinity()};
        std::array<double, 3> box_max{-box_min[0], -box_min[1], -box_min[2]};
        for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            if (chosen.count(face) != 0) {
                for (const int vertex : corners) {
                    const DVec3 p = point(vertex);
                    const double values[3] = {p.x, p.y, p.z};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        box_min[axis] = std::min(box_min[axis], values[axis]);
                        box_max[axis] = std::max(box_max[axis], values[axis]);
                    }
                }
                continue;
            }
            kept.faces.push_back({remap[static_cast<std::size_t>(corners[0])], remap[static_cast<std::size_t>(corners[1])],
                                  remap[static_cast<std::size_t>(corners[2])]});
        }
        HalfedgeMesh opened = HalfedgeMesh::from_soup(kept, false, mesh.skipped_degenerate_face_count());
        const std::vector<HalfedgeMesh::BoundaryLoop> after = opened.boundary_loops();
        if (after.size() + 1 != loops.size() || opened.component_count() != mesh.component_count() ||
            opened.non_manifold_edge_count() != mesh.non_manifold_edge_count() ||
            flagged_loop_count(after) > flagged_loop_count(loops)) {
            continue;
        }
        mesh = std::move(opened);
        strip.hole_edges = static_cast<int>(hole_count);
        strip.faces = static_cast<int>(chosen.size());
        strip.min = box_min;
        strip.max = box_max;
        return true;
    }
    return false;
}

}  // namespace


const char* to_string(EpsilonCheck check) {
    switch (check) {
    case EpsilonCheck::Large:
        return "large";
    case EpsilonCheck::TooLarge:
        return "too_large";
    case EpsilonCheck::Ok:
        break;
    }
    return "ok";
}

EpsilonCheck check_duplicate_epsilon(double epsilon, double median_edge_length) {
    if (!(median_edge_length > 0)) {
        return EpsilonCheck::Ok;
    }
    if (epsilon > kMaxEpsilonEdgeRatio * median_edge_length) {
        return EpsilonCheck::TooLarge;
    }
    if (epsilon > kLargeEpsilonEdgeRatio * median_edge_length) {
        return EpsilonCheck::Large;
    }
    return EpsilonCheck::Ok;
}

DuplicatePointDiagnosis diagnose_duplicate_points(const HalfedgeMesh& mesh, double epsilon) {
    require_valid_epsilon(epsilon);
    DuplicatePointDiagnosis diagnosis;
    diagnosis.epsilon = epsilon;
    const TriangleSoup soup = mesh.to_soup();
    const int count = static_cast<int>(soup.vertices.size());
    if (count == 0) {
        return diagnosis;
    }
    diagnosis.median_edge_length = median_edge_length(soup);
    diagnosis.epsilon_check = check_duplicate_epsilon(epsilon, diagnosis.median_edge_length);
    // Exact groups first, so the epsilon clusters below can tell whether they
    // joined distinct positions or only exact copies of one position.
    const ExactPositions exact = group_exact_positions(soup.vertices);
    std::vector<int> exact_group_size(exact.first.size(), 0);
    for (const int id : exact.id) {
        ++exact_group_size[static_cast<std::size_t>(id)];
    }
    for (const int size : exact_group_size) {
        if (size >= 2) {
            ++diagnosis.exact_duplicate_groups;
            diagnosis.exact_duplicate_vertices += size - 1;
        }
    }
    if (epsilon == 0) {
        return diagnosis;
    }
    const VertexClusters clusters = cluster_vertices(soup.vertices, exact, epsilon);
    // A cluster is a near-duplicate group when it joins at least two
    // distinct exact positions; a cluster of exact copies alone is already
    // counted above and must not be counted again.
    std::unordered_map<int, int> cluster_first_exact_id;
    std::unordered_set<int> near_clusters;
    for (int index = 0; index < count; ++index) {
        const int representative = clusters.representative[static_cast<std::size_t>(index)];
        const int id = exact.id[static_cast<std::size_t>(index)];
        const auto inserted = cluster_first_exact_id.emplace(representative, id);
        if (!inserted.second && inserted.first->second != id) {
            near_clusters.insert(representative);
        }
    }
    diagnosis.near_duplicate_groups = static_cast<int>(near_clusters.size());
    diagnosis.near_duplicate_vertices =
        (count - clusters.cluster_count) - diagnosis.exact_duplicate_vertices;
    return diagnosis;
}

RepairReport weld_duplicate_points(HalfedgeMesh& mesh, double epsilon) {
    require_valid_epsilon(epsilon);
    RepairReport report;
    report.weld_epsilon = epsilon;
    const TriangleSoup soup = mesh.to_soup();
    const int count = static_cast<int>(soup.vertices.size());
    if (count == 0) {
        return report;
    }
    const double median = median_edge_length(soup);
    if (check_duplicate_epsilon(epsilon, median) == EpsilonCheck::TooLarge) {
        throw std::invalid_argument(
            "weld epsilon " + short_number(epsilon) + " is too large for this mesh: its median edge "
            "length is " + short_number(median) + ", so welding would merge neighboring vertices "
            "and collapse the surface. The file may use another unit than expected (metres "
            "instead of millimetres, for example). Use an epsilon of at most " +
            short_number(kLargeEpsilonEdgeRatio * median) + ", or 0 to merge exact duplicates only");
    }
    const VertexClusters clusters =
        cluster_vertices(soup.vertices, group_exact_positions(soup.vertices), epsilon);
    report.vertices_merged = count - clusters.cluster_count;
    // Compact representatives in their original order; the representative
    // keeps its exact position, merged vertices move onto it.
    std::vector<int> remap(static_cast<std::size_t>(count), -1);
    TriangleSoup welded;
    welded.vertices.reserve(static_cast<std::size_t>(clusters.cluster_count));
    for (int index = 0; index < count; ++index) {
        if (clusters.representative[static_cast<std::size_t>(index)] == index) {
            remap[static_cast<std::size_t>(index)] =
                static_cast<int>(welded.vertices.size());
            welded.vertices.push_back(soup.vertices[static_cast<std::size_t>(index)]);
        }
    }
    for (int index = 0; index < count; ++index) {
        const int representative = clusters.representative[static_cast<std::size_t>(index)];
        remap[static_cast<std::size_t>(index)] = remap[static_cast<std::size_t>(representative)];
    }
    welded.faces.reserve(soup.faces.size());
    for (const std::array<int, 3>& face : soup.faces) {
        const std::array<int, 3> corners = {remap[static_cast<std::size_t>(face[0])],
                                            remap[static_cast<std::size_t>(face[1])],
                                            remap[static_cast<std::size_t>(face[2])]};
        if (corners[0] == corners[1] || corners[1] == corners[2] || corners[2] == corners[0]) {
            // The weld collapsed this face to an edge or a point.
            ++report.faces_removed;
            continue;
        }
        welded.faces.push_back(corners);
    }
    drop_repeated_faces(welded.faces, report);
    if (report.vertices_merged == 0 && report.faces_removed == 0 &&
        report.duplicate_faces_removed == 0) {
        return report;
    }
    const int skipped = mesh.skipped_degenerate_face_count();
    if (skipped > std::numeric_limits<int>::max() - report.faces_removed) {
        throw std::invalid_argument("skipped degenerate face count overflows");
    }
    mesh = HalfedgeMesh::from_soup(welded, false, skipped + report.faces_removed);
    return report;
}

std::vector<bool> detail::apply_hole_patches(HalfedgeMesh& mesh,
                                             const std::vector<HolePatch>& patches) {
    std::vector<bool> applied(patches.size(), true);
    const TriangleSoup original = mesh.to_soup();
    const int skipped = mesh.skipped_degenerate_face_count();
    bool modified = false;
    // Each round applies every patch still marked as applied. When one cannot
    // be inserted, it is unmarked and the round is redone from the original
    // mesh, which restores that hole's spikes along with everything else.
    for (;;) {
        std::vector<bool> remove(original.faces.size(), false);
        bool any_spike = false;
        for (std::size_t patch = 0; patch < patches.size(); ++patch) {
            if (applied[patch]) {
                for (const int face : patches[patch].spike_faces) {
                    remove[static_cast<std::size_t>(face)] = true;
                    any_spike = true;
                }
            }
        }
        std::vector<int> remap(original.vertices.size());
        if (any_spike) {
            // Drop the spike faces and the tips they leave unused. Vertices
            // that were already unused stay.
            std::vector<bool> used_before(original.vertices.size(), false);
            std::vector<bool> used_after(original.vertices.size(), false);
            for (std::size_t face = 0; face < original.faces.size(); ++face) {
                for (const int vertex : original.faces[face]) {
                    used_before[static_cast<std::size_t>(vertex)] = true;
                    if (!remove[face]) {
                        used_after[static_cast<std::size_t>(vertex)] = true;
                    }
                }
            }
            TriangleSoup kept;
            for (std::size_t vertex = 0; vertex < original.vertices.size(); ++vertex) {
                if (used_before[vertex] && !used_after[vertex]) {
                    remap[vertex] = -1;
                    continue;
                }
                remap[vertex] = static_cast<int>(kept.vertices.size());
                kept.vertices.push_back(original.vertices[vertex]);
            }
            for (std::size_t face = 0; face < original.faces.size(); ++face) {
                if (!remove[face]) {
                    const std::array<int, 3>& corners = original.faces[face];
                    kept.faces.push_back({remap[static_cast<std::size_t>(corners[0])],
                                          remap[static_cast<std::size_t>(corners[1])],
                                          remap[static_cast<std::size_t>(corners[2])]});
                }
            }
            mesh = HalfedgeMesh::from_soup(kept, false, skipped);
        } else {
            for (std::size_t vertex = 0; vertex < remap.size(); ++vertex) {
                remap[vertex] = static_cast<int>(vertex);
            }
            if (modified) {
                mesh = HalfedgeMesh::from_soup(original, false, skipped);
            }
        }
        modified = true;

        bool failed = false;
        for (std::size_t patch = 0; patch < patches.size() && !failed; ++patch) {
            if (!applied[patch]) {
                continue;
            }
            for (const std::array<int, 3>& triangle : patches[patch].triangles) {
                // A dropped vertex maps to -1, which add_triangle rejects.
                if (!mesh.add_triangle(remap[static_cast<std::size_t>(triangle[0])],
                                       remap[static_cast<std::size_t>(triangle[1])],
                                       remap[static_cast<std::size_t>(triangle[2])])) {
                    applied[patch] = false;
                    failed = true;
                    break;
                }
            }
        }
        if (!failed) {
            return applied;
        }
    }
}

RepairReport fill_small_holes(HalfedgeMesh& mesh, int max_boundary_edges,
                              bool fill_outer_boundaries) {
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

    const int largest = largest_loop_index(loops);
    const TriangleSoup soup = mesh.to_soup();
    const std::vector<Vec3> positions = soup.vertices;
    // Undirected edges of the mesh as it is now. A patch must not reuse one
    // of them as a diagonal.
    std::unordered_set<std::uint64_t> mesh_edges;
    for (const std::array<int, 3>& face : soup.faces) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            mesh_edges.insert(undirected_edge_key(face[corner], face[(corner + 1) % 3]));
        }
    }
    const std::vector<const char*> outer =
        fill_outer_boundaries ? std::vector<const char*>(loops.size(), nullptr)
                              : find_outer_boundaries(mesh, soup, loops);

    // Holes that can be filled, by the limits alone.
    std::vector<const char*> reasons(loops.size(), nullptr);
    std::unordered_set<int> rim;
    for (int index = 0; index < report.boundary_loops_found; ++index) {
        const HalfedgeMesh::BoundaryLoop& loop = loops[static_cast<std::size_t>(index)];
        const int edges = static_cast<int>(loop.vertices.size());
        const char*& reason = reasons[static_cast<std::size_t>(index)];
        if (loop.nonmanifold_edge) {
            reason = "touches non-manifold edge";
        } else if (loop.nonmanifold_vertex) {
            reason = "touches non-manifold vertex";
        } else if (outer[static_cast<std::size_t>(index)] != nullptr) {
            reason = outer[static_cast<std::size_t>(index)];
            report.outer_boundaries_kept += reason == kOuterBoundaryReason ? 1 : 0;
        } else if (edges > max_boundary_edges) {
            reason = "exceeds max_boundary_edges";
        } else if (edges > kMaxBoundaryEdges) {
            reason = "boundary too long to triangulate";
        } else if (edges < 3) {
            reason = "degenerate boundary";
        } else if (edges > 3) {
            rim.insert(loop.vertices.begin(), loop.vertices.end());
        }
    }
    const RimFaces rim_faces = rim.empty() ? RimFaces{} : collect_rim_faces(soup, rim);

    // Plan every hole against the unchanged mesh, then apply the plans. A hole
    // that cannot be triangulated never gets a plan, so its spikes stay.
    std::vector<detail::HolePatch> patches;
    std::vector<int> patch_loop;
    for (int index = 0; index < report.boundary_loops_found; ++index) {
        const char*& reason = reasons[static_cast<std::size_t>(index)];
        if (reason != nullptr) {
            continue;
        }
        HalfedgeMesh::BoundaryLoop loop = loops[static_cast<std::size_t>(index)];
        detail::HolePatch patch;
        if (loop.vertices.size() > 3) {
            patch.spike_faces = strip_folded_spikes(loop, soup, rim_faces);
        }
        PreparedLoop prepared = prepare_loop(loop, positions);
        prepared.existing_edges = &mesh_edges;
        patch.triangles = triangulate_loop(prepared);
        if (patch.triangles.empty()) {
            // The loop folds over itself along its average normal. Try again
            // without that normal, and keep the result only if it is clean.
            const std::vector<std::array<int, 3>> relaxed = triangulate_loop_relaxed(prepared);
            if (!relaxed.empty() && check_relaxed_patch(prepared, relaxed, soup, patch.spike_faces)) {
                for (const std::array<int, 3>& t : relaxed) {
                    patch.triangles.push_back({prepared.ids[static_cast<std::size_t>(t[0])],
                                               prepared.ids[static_cast<std::size_t>(t[1])],
                                               prepared.ids[static_cast<std::size_t>(t[2])]});
                }
            }
        }
        if (patch.triangles.empty()) {
            reason = "cannot triangulate boundary";
            continue;
        }
        patches.push_back(std::move(patch));
        patch_loop.push_back(index);
    }

    bool filled_largest = false;
    const std::vector<bool> applied = detail::apply_hole_patches(mesh, patches);
    for (std::size_t patch = 0; patch < patches.size(); ++patch) {
        const int index = patch_loop[patch];
        if (!applied[patch]) {
            reasons[static_cast<std::size_t>(index)] = "could not insert patch";
            continue;
        }
        report.holes_filled += 1;
        report.faces_added += static_cast<int>(patches[patch].triangles.size());
        report.rim_spike_faces_removed += static_cast<int>(patches[patch].spike_faces.size());
        if (index == largest) {
            filled_largest = true;
        }
    }
    // Holes that still cannot be triangulated: open the ones that are cut
    // off from the outer boundary only by a thin strip of faces.
    std::vector<std::size_t> twisted;
    for (std::size_t index = 0; index < loops.size(); ++index) {
        if (reasons[index] != nullptr && std::strcmp(reasons[index], "cannot triangulate boundary") == 0) {
            twisted.push_back(index);
        }
    }
    if (!twisted.empty()) {
        std::vector<Vec3> outer_first;
        for (std::size_t index = 0; index < loops.size(); ++index) {
            if (reasons[index] == kOuterBoundaryReason) {
                outer_first.push_back(positions[static_cast<std::size_t>(loops[index].vertices.front())]);
            }
        }
        for (const std::size_t index : twisted) {
            const TriangleSoup current = mesh.to_soup();
            const std::vector<HalfedgeMesh::BoundaryLoop> now = mesh.boundary_loops();
            const int hole = find_loop_at(now, current,
                                          positions[static_cast<std::size_t>(loops[index].vertices.front())],
                                          loops[index].vertices.size());
            if (hole < 0) {
                continue;
            }
            // Outer boundaries keep their length until a strip joins one, so
            // they are found by their first vertex and any length.
            for (std::size_t outer = 0; outer < outer_first.size(); ++outer) {
                int found = -1;
                for (int candidate = 0; candidate < static_cast<int>(now.size()) && found < 0; ++candidate) {
                    if (candidate == hole) {
                        continue;
                    }
                    for (const int vertex : now[static_cast<std::size_t>(candidate)].vertices) {
                        if (same_position(current.vertices[static_cast<std::size_t>(vertex)], outer_first[outer])) {
                            found = candidate;
                            break;
                        }
                    }
                }
                EdgeStrip strip;
                if (found >= 0 && remove_edge_strip(mesh, now, hole, found, strip)) {
                    report.edge_strips_removed += 1;
                    report.edge_strip_faces_removed += strip.faces;
                    report.edge_strips.push_back(strip);
                    reasons[index] = nullptr;
                    break;
                }
            }
        }
    }

    for (std::size_t index = 0; index < loops.size(); ++index) {
        if (reasons[index] != nullptr) {
            skip_loop(report, static_cast<int>(loops[index].vertices.size()), reasons[index]);
        }
    }

    // One invariant check per repair pass, not per added triangle or per
    // loop: add_triangle() no longer validates, so this is where a broken
    // twin pairing or edge index is caught before the caller writes the
    // mesh.
    mesh.validate_invariants();
    report.holes_skipped = static_cast<int>(report.skipped.size());
    report.largest_boundary_preserved = !filled_largest;
    return report;
}

std::vector<unsigned char> added_face_flags(const HalfedgeMesh& mesh,
                                            const RepairReport& fill_report) {
    const int face_count = mesh.face_count();
    if (fill_report.faces_added < 0 || fill_report.faces_added > face_count) {
        throw std::invalid_argument("fill report does not match the mesh");
    }
    std::vector<unsigned char> flags(static_cast<std::size_t>(face_count), 0);
    std::fill(flags.end() - fill_report.faces_added, flags.end(), static_cast<unsigned char>(1));
    return flags;
}

RepairReport remove_small_components(HalfedgeMesh& mesh, int min_faces, bool keep_largest) {
    RepairReport report;
    const int face_count = mesh.face_count();
    if (face_count == 0) {
        return report;
    }
    const std::vector<std::vector<int>> components = component_faces(mesh);
    std::vector<bool> remove_component(components.size(), false);
    if (keep_largest) {
        // Components are ordered by lowest face index, so the first maximum
        // wins the tie, as documented.
        std::size_t largest = 0;
        for (std::size_t index = 1; index < components.size(); ++index) {
            if (components[index].size() > components[largest].size()) {
                largest = index;
            }
        }
        for (std::size_t index = 0; index < components.size(); ++index) {
            remove_component[index] = index != largest;
        }
    } else {
        // Every component has at least one face, so min_faces <= 1 removes
        // nothing.
        if (min_faces <= 1) {
            return report;
        }
        for (std::size_t index = 0; index < components.size(); ++index) {
            remove_component[index] =
                static_cast<int>(components[index].size()) < min_faces;
        }
    }

    std::vector<bool> keep_face(static_cast<std::size_t>(face_count), false);
    for (std::size_t index = 0; index < components.size(); ++index) {
        if (remove_component[index]) {
            ++report.components_removed;
            report.faces_removed += static_cast<int>(components[index].size());
        } else {
            for (const int face : components[index]) {
                keep_face[static_cast<std::size_t>(face)] = true;
            }
        }
    }
    if (report.components_removed == 0) {
        return report;
    }

    // Rebuild from a soup of the kept faces only, remapping to the vertices
    // those faces use. Kept faces keep their relative order and kept
    // vertices keep their original order, so only indices after a dropped
    // vertex shift down. from_soup() rebuilds the half-edge structure and
    // drops the orphaned vertices.
    const TriangleSoup soup = mesh.to_soup();
    const int skipped = mesh.skipped_degenerate_face_count();
    TriangleSoup kept;
    std::vector<bool> used(soup.vertices.size(), false);
    for (int face = 0; face < face_count; ++face) {
        if (!keep_face[static_cast<std::size_t>(face)]) {
            continue;
        }
        for (const int vertex : soup.faces[static_cast<std::size_t>(face)]) {
            used[static_cast<std::size_t>(vertex)] = true;
        }
    }
    std::vector<int> remap(soup.vertices.size(), -1);
    for (std::size_t vertex = 0; vertex < soup.vertices.size(); ++vertex) {
        if (!used[vertex]) {
            continue;
        }
        remap[vertex] = static_cast<int>(kept.vertices.size());
        kept.vertices.push_back(soup.vertices[vertex]);
    }
    for (int face = 0; face < face_count; ++face) {
        if (!keep_face[static_cast<std::size_t>(face)]) {
            continue;
        }
        std::array<int, 3> remapped{};
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (int corner = 0; corner < 3; ++corner) {
            remapped[static_cast<std::size_t>(corner)] =
                remap[static_cast<std::size_t>(corners[static_cast<std::size_t>(corner)])];
        }
        kept.faces.push_back(remapped);
    }
    mesh = HalfedgeMesh::from_soup(kept, false, skipped);
    return report;
}

RepairReport fix_non_manifold(HalfedgeMesh& mesh) {
    RepairReport report;
    const int initial_non_manifold = mesh.non_manifold_edge_count();
    if (mesh.face_count() == 0) {
        return report;
    }
    for (int pass = 0; pass < 5; ++pass) {
        if (!split_non_manifold_vertices(mesh)) {
            break;
        }
    }
    report.non_manifold_edges_fixed =
        initial_non_manifold - mesh.non_manifold_edge_count();
    return report;
}

}  // namespace meshready
