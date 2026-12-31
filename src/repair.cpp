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
    // Per polygon edge: false when the old face across it is a sliver whose
    // normal cannot be trusted (see kBendMinHeightRatio). Empty means all
    // are trusted. Only the bend measure of a smooth patch reads it.
    std::vector<char> edge_trusted;
};

// A triangle whose height is under 5% of its longest edge is a scanner
// sliver: too thin to see, and its normal can point anywhere. Bends against
// it are not counted when a patch is judged. Patch triangles always count.
constexpr double kBendMinHeightRatio = 0.05;

bool thin_triangle(const DVec3& a, const DVec3& b, const DVec3& c) {
    const double longest = std::max({length(sub(b, a)), length(sub(c, b)), length(sub(a, c))});
    return !(length(cross(sub(b, a), sub(c, a))) >= kBendMinHeightRatio * longest * longest);
}

bool edge_trusted(const PreparedLoop& loop, int edge) {
    return loop.edge_trusted.empty() || loop.edge_trusted[static_cast<std::size_t>(edge)] != 0;
}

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

// --- Refining and fairing a patch -------------------------------------------
//
// A patch made only of rim vertices is a flat lid. Where the surface around
// the hole is curved, such as a cusp or the side of a tooth, the lid meets
// the rim at a sharp bend, and a rim vertex that sticks out pulls long, steep
// triangles across the whole hole. Liepa 2003 refines the patch until its
// triangles are about as big as the faces around the hole, then moves only the
// new interior vertices so that the patch continues the surrounding surface:
// the umbrella operator applied twice is made as small as possible, with the
// rim vertices and the rest of the mesh held fixed. The rim vertices take part
// with their whole neighborhood, old faces and patch together, which is what
// carries the slope of the surface into the patch.
//
// The result is used only when it passes the same checks as a relaxed patch
// (no fold over 135 degrees, no crossings) and bends less sharply than the
// flat lid at its worst edge. Otherwise the flat lid is kept, so a hole that
// was filled before is still filled, with the same faces.

constexpr double kRefineAlpha = 1.41421356237309504880;  // sqrt(2), Liepa 2003
constexpr int kMaxRefineRounds = 32;
constexpr int kMaxRelaxSweeps = 32;
// New vertices per hole. A 512-edge loop around a disk of the mesh's own
// density needs far fewer; this only stops a pathological input.
constexpr int kMaxPatchVertices = 8192;
constexpr int kMaxFairIterations = 4000;

struct FairPatch {
    // Rim points first, in polygon order, then the new interior points.
    std::vector<DVec3> points;
    // Corners as indices into points, wound like the polygon.
    std::vector<std::array<int, 3>> triangles;
    int rim = 0;
};

DVec3 add(const DVec3& a, const DVec3& b) { return DVec3{a.x + b.x, a.y + b.y, a.z + b.z}; }

DVec3 scale(const DVec3& a, double factor) { return DVec3{a.x * factor, a.y * factor, a.z * factor}; }

DVec3 local_normal(const FairPatch& patch, const std::array<int, 3>& t) {
    const DVec3& a = patch.points[static_cast<std::size_t>(t[0])];
    return cross(sub(patch.points[static_cast<std::size_t>(t[1])], a),
                 sub(patch.points[static_cast<std::size_t>(t[2])], a));
}

// Interior angle of triangle (a, b, c) at c.
double corner_angle(const DVec3& a, const DVec3& b, const DVec3& c) {
    return dihedral_angle(sub(a, c), sub(b, c));
}

std::uint64_t directed_edge_key(int a, int b) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(b);
}

// Which triangle holds each directed edge of a patch, kept up to date while
// edges are flipped.
struct PatchEdges {
    std::unordered_map<std::uint64_t, int> directed;

    explicit PatchEdges(const FairPatch& patch) {
        directed.reserve(patch.triangles.size() * 3);
        for (int index = 0; index < static_cast<int>(patch.triangles.size()); ++index) {
            const std::array<int, 3>& t = patch.triangles[static_cast<std::size_t>(index)];
            for (int corner = 0; corner < 3; ++corner) {
                directed[directed_edge_key(t[static_cast<std::size_t>(corner)],
                                           t[static_cast<std::size_t>((corner + 1) % 3)])] = index;
            }
        }
    }
    int find(int a, int b) const {
        const auto found = directed.find(directed_edge_key(a, b));
        return found == directed.end() ? -1 : found->second;
    }
    bool has_edge(int a, int b) const { return find(a, b) >= 0 || find(b, a) >= 0; }
};

// Triangle `index` holds a -> b -> c, `other` holds b -> a -> d. Replace edge
// a-b by c-d: (a, d, c) and (d, b, c).
void flip_edge(FairPatch& patch, PatchEdges& edges, int index, int other, int a, int b, int c, int d) {
    patch.triangles[static_cast<std::size_t>(index)] = {a, d, c};
    patch.triangles[static_cast<std::size_t>(other)] = {d, b, c};
    edges.directed.erase(directed_edge_key(a, b));
    edges.directed.erase(directed_edge_key(b, a));
    edges.directed[directed_edge_key(a, d)] = index;
    edges.directed[directed_edge_key(d, c)] = index;
    edges.directed[directed_edge_key(c, a)] = index;
    edges.directed[directed_edge_key(d, b)] = other;
    edges.directed[directed_edge_key(b, c)] = other;
    edges.directed[directed_edge_key(c, d)] = other;
}

// The quad around interior edge a -> b of triangle `index`, if that edge
// could be flipped: returns the other triangle and its far corner d.
bool flippable(const FairPatch& patch, const PatchEdges& edges, const PreparedLoop& loop, int a, int b, int c,
               int& other, int& d) {
    other = edges.find(b, a);
    if (other < 0) {
        return false;  // a rim side
    }
    d = -1;
    for (const int corner : patch.triangles[static_cast<std::size_t>(other)]) {
        if (corner != a && corner != b) {
            d = corner;
        }
    }
    if (d < 0 || d == c || edges.has_edge(c, d)) {
        return false;
    }
    return !(c < patch.rim && d < patch.rim && loop.existing_edges != nullptr &&
             loop.existing_edges->count(undirected_edge_key(loop.ids[static_cast<std::size_t>(c)],
                                                            loop.ids[static_cast<std::size_t>(d)])) != 0);
}

// Flip interior edges that are not locally Delaunay (the two opposite angles
// add up to more than 180 degrees), as Liepa does after each refinement.
void relax_patch(FairPatch& patch, const PreparedLoop& loop) {
    PatchEdges edges(patch);
    for (int sweep = 0; sweep < kMaxRelaxSweeps; ++sweep) {
        bool flipped = false;
        for (int index = 0; index < static_cast<int>(patch.triangles.size()); ++index) {
            for (int corner = 0; corner < 3; ++corner) {
                const std::array<int, 3> t = patch.triangles[static_cast<std::size_t>(index)];
                const int a = t[static_cast<std::size_t>(corner)];
                const int b = t[static_cast<std::size_t>((corner + 1) % 3)];
                const int c = t[static_cast<std::size_t>((corner + 2) % 3)];
                int other = -1;
                int d = -1;
                if (!flippable(patch, edges, loop, a, b, c, other, d)) {
                    continue;
                }
                const DVec3& pa = patch.points[static_cast<std::size_t>(a)];
                const DVec3& pb = patch.points[static_cast<std::size_t>(b)];
                const DVec3& pc = patch.points[static_cast<std::size_t>(c)];
                const DVec3& pd = patch.points[static_cast<std::size_t>(d)];
                if (!(corner_angle(pa, pb, pc) + corner_angle(pb, pa, pd) > kPi + 1e-9)) {
                    continue;
                }
                const DVec3 before = add(local_normal(patch, t),
                                         local_normal(patch, patch.triangles[static_cast<std::size_t>(other)]));
                const DVec3 n1 = local_normal(patch, {a, d, c});
                const DVec3 n2 = local_normal(patch, {d, b, c});
                if (!(dot(n1, before) > 0) || !(dot(n2, before) > 0) || !(0.5 * length(n1) > 1e-14) ||
                    !(0.5 * length(n2) > 1e-14)) {
                    continue;
                }
                flip_edge(patch, edges, index, other, a, b, c, d);
                flipped = true;
            }
        }
        if (!flipped) {
            return;
        }
    }
}

// Split triangles at their centroid while they are large compared with the
// edges around their corners (Liepa's density test, alpha = sqrt 2).
// `sigma` holds the rim vertices' mean edge length and grows with the patch.
void refine_patch(FairPatch& patch, std::vector<double>& sigma, const PreparedLoop& loop) {
    for (int round = 0; round < kMaxRefineRounds; ++round) {
        bool split = false;
        const std::size_t count = patch.triangles.size();
        for (std::size_t index = 0; index < count; ++index) {
            if (static_cast<int>(patch.points.size()) - patch.rim >= kMaxPatchVertices) {
                break;
            }
            const std::array<int, 3> t = patch.triangles[index];
            const DVec3 centroid = scale(add(add(patch.points[static_cast<std::size_t>(t[0])],
                                                 patch.points[static_cast<std::size_t>(t[1])]),
                                             patch.points[static_cast<std::size_t>(t[2])]),
                                         1.0 / 3.0);
            const double centroid_sigma = (sigma[static_cast<std::size_t>(t[0])] +
                                           sigma[static_cast<std::size_t>(t[1])] +
                                           sigma[static_cast<std::size_t>(t[2])]) /
                                          3.0;
            bool large = true;
            for (const int corner : t) {
                const double reach =
                    kRefineAlpha * length(sub(centroid, patch.points[static_cast<std::size_t>(corner)]));
                if (!(reach > centroid_sigma) || !(reach > sigma[static_cast<std::size_t>(corner)])) {
                    large = false;
                    break;
                }
            }
            if (!large) {
                continue;
            }
            const int middle = static_cast<int>(patch.points.size());
            patch.points.push_back(centroid);
            sigma.push_back(centroid_sigma);
            patch.triangles[index] = {t[0], t[1], middle};
            patch.triangles.push_back({t[1], t[2], middle});
            patch.triangles.push_back({t[2], t[0], middle});
            split = true;
        }
        if (!split) {
            return;
        }
        relax_patch(patch, loop);
    }
}

// Flip interior edges where that lowers the worst bend among the two
// triangles and their neighbors. The Delaunay flips above keep triangles
// well shaped but cannot see that a thin triangle on a sharp rim corner
// stands up against the rest of the patch.
void improve_bends(FairPatch& patch, const PreparedLoop& loop) {
    const int count = patch.rim;
    PatchEdges edges(patch);
    std::vector<DVec3> normals;
    normals.reserve(patch.triangles.size());
    for (const std::array<int, 3>& t : patch.triangles) {
        normals.push_back(local_normal(patch, t));
    }
    // Normal of whatever lies across directed edge a -> b of a triangle:
    // the patch triangle holding b -> a, or the old face on a rim side.
    const auto across = [&](int a, int b, DVec3& normal) {
        const int found = edges.find(b, a);
        if (found >= 0) {
            normal = normals[static_cast<std::size_t>(found)];
            return true;
        }
        if (a < count && b < count && (b == (a + 1) % count || a == (b + 1) % count)) {
            const int side = b == (a + 1) % count ? a : b;
            if (!edge_trusted(loop, side)) {
                return false;  // a sliver across: no reliable neighbor
            }
            normal = loop.edge_normals[static_cast<std::size_t>(side)];
            return true;
        }
        return false;
    };
    // Worst bend of two triangles sharing an edge, with their two outer
    // neighbors each.
    const auto worst_of = [](const DVec3& left, const DVec3& right, const std::array<const DVec3*, 4>& outer) {
        if (!(0.5 * length(left) > 1e-14) || !(0.5 * length(right) > 1e-14)) {
            return kPi;
        }
        double worst = dihedral_angle(left, right);
        for (int side = 0; side < 4; ++side) {
            if (outer[static_cast<std::size_t>(side)] != nullptr) {
                const DVec3& own = side < 2 ? left : right;
                worst = std::max(worst, dihedral_angle(own, *outer[static_cast<std::size_t>(side)]));
            }
        }
        return worst;
    };
    for (int sweep = 0; sweep < kMaxRelaxSweeps; ++sweep) {
        bool flipped = false;
        for (int index = 0; index < static_cast<int>(patch.triangles.size()); ++index) {
            for (int corner = 0; corner < 3; ++corner) {
                const std::array<int, 3> t = patch.triangles[static_cast<std::size_t>(index)];
                const int a = t[static_cast<std::size_t>(corner)];
                const int b = t[static_cast<std::size_t>((corner + 1) % 3)];
                const int c = t[static_cast<std::size_t>((corner + 2) % 3)];
                int other = -1;
                int d = -1;
                if (!flippable(patch, edges, loop, a, b, c, other, d)) {
                    continue;
                }
                // Outer edges of the quad a -> d -> b -> c.
                DVec3 out_ad, out_db, out_bc, out_ca;
                const DVec3* ad = across(a, d, out_ad) ? &out_ad : nullptr;
                const DVec3* db = across(d, b, out_db) ? &out_db : nullptr;
                const DVec3* bc = across(b, c, out_bc) ? &out_bc : nullptr;
                const DVec3* ca = across(c, a, out_ca) ? &out_ca : nullptr;
                // Now (a, b, c) meets b->c and c->a; (b, a, d) meets a->d and d->b.
                const double now = worst_of(normals[static_cast<std::size_t>(index)],
                                            normals[static_cast<std::size_t>(other)], {bc, ca, ad, db});
                // After (a, d, c) meets a->d and c->a; (d, b, c) meets d->b and b->c.
                const DVec3 first = local_normal(patch, {a, d, c});
                const DVec3 second = local_normal(patch, {d, b, c});
                const double then = worst_of(first, second, {ad, ca, db, bc});
                if (!(then < now - 1e-6)) {
                    continue;
                }
                flip_edge(patch, edges, index, other, a, b, c, d);
                normals[static_cast<std::size_t>(index)] = first;
                normals[static_cast<std::size_t>(other)] = second;
                flipped = true;
            }
        }
        if (!flipped) {
            return;
        }
    }
}

// One umbrella-operator row: L(v) = mean of the neighbors - v, split into
// the unknown (new) vertices and a known part.
struct UmbrellaRow {
    std::vector<std::pair<int, double>> unknowns;  // column, weight
    DVec3 known;
};

// Move the new vertices so that the sum of |L(v)|^2 is as small as possible
// (conjugate gradients on the normal equations, Jacobi preconditioned). With
// `with_rim` the sum runs over the rim and the new vertices, which makes the
// patch continue the slope of the surface (umbrella operator twice); without
// it only over the new vertices, which puts each at the mean of its
// neighbors (umbrella once, a membrane). `rim_ring_local` and `ring` list,
// for each rim vertex, its old neighbors on this rim and the positions of
// the others.
void fair_patch(FairPatch& patch, const std::vector<std::vector<int>>& rim_ring_local,
                const std::vector<std::vector<DVec3>>& ring, bool with_rim) {
    const int unknown_count = static_cast<int>(patch.points.size()) - patch.rim;
    if (unknown_count <= 0) {
        return;
    }
    std::vector<std::vector<int>> neighbors(patch.points.size());
    const auto link = [&neighbors](int a, int b) {
        std::vector<int>& list = neighbors[static_cast<std::size_t>(a)];
        if (std::find(list.begin(), list.end(), b) == list.end()) {
            list.push_back(b);
        }
    };
    for (const std::array<int, 3>& t : patch.triangles) {
        for (int corner = 0; corner < 3; ++corner) {
            link(t[static_cast<std::size_t>(corner)], t[static_cast<std::size_t>((corner + 1) % 3)]);
            link(t[static_cast<std::size_t>((corner + 1) % 3)], t[static_cast<std::size_t>(corner)]);
        }
    }
    for (int vertex = 0; vertex < patch.rim; ++vertex) {
        for (const int other : rim_ring_local[static_cast<std::size_t>(vertex)]) {
            link(vertex, other);
        }
    }

    std::vector<UmbrellaRow> rows;
    for (int vertex = with_rim ? 0 : patch.rim; vertex < static_cast<int>(patch.points.size()); ++vertex) {
        const std::vector<int>& list = neighbors[static_cast<std::size_t>(vertex)];
        const std::vector<DVec3>* outside = vertex < patch.rim ? &ring[static_cast<std::size_t>(vertex)] : nullptr;
        const std::size_t degree = list.size() + (outside != nullptr ? outside->size() : 0);
        if (degree == 0) {
            continue;
        }
        const double weight = 1.0 / static_cast<double>(degree);
        UmbrellaRow row;
        bool any = false;
        const auto term = [&](int index, double w) {
            if (index >= patch.rim) {
                row.unknowns.emplace_back(index - patch.rim, w);
                any = true;
            } else {
                row.known = add(row.known, scale(patch.points[static_cast<std::size_t>(index)], w));
            }
        };
        for (const int other : list) {
            term(other, weight);
        }
        if (outside != nullptr) {
            for (const DVec3& point : *outside) {
                row.known = add(row.known, scale(point, weight));
            }
        }
        term(vertex, -1.0);
        if (any) {
            rows.push_back(std::move(row));
        }
    }

    // Normal equations (A^T A) x = -A^T b, three right-hand sides.
    const auto apply = [&](const std::vector<DVec3>& x, std::vector<DVec3>& out) {
        std::fill(out.begin(), out.end(), DVec3{});
        for (const UmbrellaRow& row : rows) {
            DVec3 value;
            for (const auto& entry : row.unknowns) {
                value = add(value, scale(x[static_cast<std::size_t>(entry.first)], entry.second));
            }
            for (const auto& entry : row.unknowns) {
                DVec3& target = out[static_cast<std::size_t>(entry.first)];
                target = add(target, scale(value, entry.second));
            }
        }
    };
    const std::size_t n = static_cast<std::size_t>(unknown_count);
    std::vector<double> diagonal(n, 0.0);
    std::vector<DVec3> rhs(n);
    for (const UmbrellaRow& row : rows) {
        for (const auto& entry : row.unknowns) {
            diagonal[static_cast<std::size_t>(entry.first)] += entry.second * entry.second;
            DVec3& target = rhs[static_cast<std::size_t>(entry.first)];
            target = sub(target, scale(row.known, entry.second));
        }
    }
    std::vector<DVec3> x(n);
    for (std::size_t index = 0; index < n; ++index) {
        x[index] = patch.points[static_cast<std::size_t>(patch.rim) + index];
    }
    std::vector<DVec3> r(n), z(n), p(n), q(n);
    apply(x, q);
    for (std::size_t index = 0; index < n; ++index) {
        r[index] = sub(rhs[index], q[index]);
    }
    const auto precondition = [&](const std::vector<DVec3>& in, std::vector<DVec3>& out) {
        for (std::size_t index = 0; index < n; ++index) {
            out[index] = diagonal[index] > 0 ? scale(in[index], 1.0 / diagonal[index]) : in[index];
        }
    };
    const auto dots = [&](const std::vector<DVec3>& a, const std::vector<DVec3>& b) {
        DVec3 total;
        for (std::size_t index = 0; index < n; ++index) {
            total.x += a[index].x * b[index].x;
            total.y += a[index].y * b[index].y;
            total.z += a[index].z * b[index].z;
        }
        return total;
    };
    precondition(r, z);
    p = z;
    DVec3 rz = dots(r, z);
    const DVec3 start = dots(rhs, rhs);
    const double tolerance = 1e-20 * std::max({start.x, start.y, start.z, 1e-300});
    for (int iteration = 0; iteration < kMaxFairIterations; ++iteration) {
        const DVec3 rr = dots(r, r);
        if (rr.x + rr.y + rr.z <= tolerance) {
            break;
        }
        apply(p, q);
        const DVec3 pq = dots(p, q);
        const DVec3 alpha{pq.x > 0 ? rz.x / pq.x : 0, pq.y > 0 ? rz.y / pq.y : 0, pq.z > 0 ? rz.z / pq.z : 0};
        for (std::size_t index = 0; index < n; ++index) {
            x[index] = add(x[index], DVec3{alpha.x * p[index].x, alpha.y * p[index].y, alpha.z * p[index].z});
            r[index] = sub(r[index], DVec3{alpha.x * q[index].x, alpha.y * q[index].y, alpha.z * q[index].z});
        }
        precondition(r, z);
        const DVec3 next = dots(r, z);
        const DVec3 beta{rz.x > 0 ? next.x / rz.x : 0, rz.y > 0 ? next.y / rz.y : 0, rz.z > 0 ? next.z / rz.z : 0};
        for (std::size_t index = 0; index < n; ++index) {
            p[index] = add(z[index], DVec3{beta.x * p[index].x, beta.y * p[index].y, beta.z * p[index].z});
        }
        rz = next;
    }
    for (std::size_t index = 0; index < n; ++index) {
        if (std::isfinite(x[index].x) && std::isfinite(x[index].y) && std::isfinite(x[index].z)) {
            patch.points[static_cast<std::size_t>(patch.rim) + index] = x[index];
        }
    }
}

struct Box {
    DVec3 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
              std::numeric_limits<double>::infinity()};
    DVec3 high{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
               -std::numeric_limits<double>::infinity()};
    void grow(const DVec3& p) {
        low = DVec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = DVec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    bool overlaps(const Box& other, double pad) const {
        return !(high.x < other.low.x - pad || low.x > other.high.x + pad || high.y < other.low.y - pad ||
                 low.y > other.high.y + pad || high.z < other.low.z - pad || low.z > other.high.z + pad);
    }
};

// Worst bend of a patch: the largest angle between the normals of two patch
// triangles that share an edge, or of a patch triangle and the old face
// across a rim side. Returns pi when a triangle has no area.
double patch_worst_bend(const FairPatch& patch, const PreparedLoop& loop) {
    const int count = patch.rim;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> by_edge;
    std::vector<DVec3> normals;
    normals.reserve(patch.triangles.size());
    double worst = 0;
    double extent = 0;
    for (const DVec3& p : patch.points) {
        extent = std::max({extent, std::abs(p.x - patch.points[0].x), std::abs(p.y - patch.points[0].y),
                           std::abs(p.z - patch.points[0].z)});
    }
    const double min_area = 1e-12 * std::max(extent * extent, 1e-300);
    for (std::size_t index = 0; index < patch.triangles.size(); ++index) {
        const std::array<int, 3>& t = patch.triangles[index];
        normals.push_back(local_normal(patch, t));
        if (!(0.5 * length(normals.back()) > min_area)) {
            return kPi;
        }
        for (int corner = 0; corner < 3; ++corner) {
            const int a = t[static_cast<std::size_t>(corner)];
            const int b = t[static_cast<std::size_t>((corner + 1) % 3)];
            by_edge[undirected_edge_key(a, b)].push_back(index);
            if (a < count && b < count && (b == (a + 1) % count || a == (b + 1) % count)) {
                const int low = (b == (a + 1) % count) ? a : b;
                // An old sliver across the side is left out of the measure.
                if (edge_trusted(loop, low)) {
                    worst = std::max(worst, dihedral_angle(normals.back(),
                                                           loop.edge_normals[static_cast<std::size_t>(low)]));
                }
            }
        }
    }
    for (const auto& entry : by_edge) {
        if (entry.second.size() == 2) {
            worst = std::max(worst, dihedral_angle(normals[entry.second[0]], normals[entry.second[1]]));
        }
    }
    return worst;
}

// No two patch triangles pass through each other, and none passes through a
// face of the mesh (faces in `removed` are ignored).
bool patch_is_clear(const FairPatch& patch, const PreparedLoop& loop, const TriangleSoup& soup,
                    const std::vector<int>& removed) {
    const auto corner_ids = [&](const std::array<int, 3>& t) {
        std::array<int, 3> ids{};
        for (int corner = 0; corner < 3; ++corner) {
            const int local = t[static_cast<std::size_t>(corner)];
            // New vertices get ids no mesh vertex has.
            ids[static_cast<std::size_t>(corner)] =
                local < patch.rim ? loop.ids[static_cast<std::size_t>(local)] : -1 - local;
        }
        return ids;
    };
    const auto corner_points = [&](const std::array<int, 3>& t) {
        return std::array<DVec3, 3>{patch.points[static_cast<std::size_t>(t[0])],
                                    patch.points[static_cast<std::size_t>(t[1])],
                                    patch.points[static_cast<std::size_t>(t[2])]};
    };
    Box all;
    std::vector<Box> boxes(patch.triangles.size());
    for (std::size_t index = 0; index < patch.triangles.size(); ++index) {
        for (const int corner : patch.triangles[index]) {
            boxes[index].grow(patch.points[static_cast<std::size_t>(corner)]);
        }
        all.grow(boxes[index].low);
        all.grow(boxes[index].high);
    }
    const double pad = 1e-9 * std::max({1.0, all.high.x - all.low.x, all.high.y - all.low.y,
                                        all.high.z - all.low.z});
    for (std::size_t first = 0; first < patch.triangles.size(); ++first) {
        for (std::size_t second = first + 1; second < patch.triangles.size(); ++second) {
            if (!boxes[first].overlaps(boxes[second], pad)) {
                continue;
            }
            if (triangles_cross(corner_ids(patch.triangles[first]), corner_points(patch.triangles[first]),
                                corner_ids(patch.triangles[second]), corner_points(patch.triangles[second]))) {
                return false;
            }
        }
    }
    for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
        const std::array<int, 3>& ids = soup.faces[static_cast<std::size_t>(face)];
        std::array<DVec3, 3> q;
        Box box;
        for (int corner = 0; corner < 3; ++corner) {
            q[static_cast<std::size_t>(corner)] =
                to_dvec(soup.vertices[static_cast<std::size_t>(ids[static_cast<std::size_t>(corner)])]);
            box.grow(q[static_cast<std::size_t>(corner)]);
        }
        if (!box.overlaps(all, pad) || std::find(removed.begin(), removed.end(), face) != removed.end()) {
            continue;
        }
        for (std::size_t index = 0; index < patch.triangles.size(); ++index) {
            if (box.overlaps(boxes[index], pad) &&
                triangles_cross(corner_ids(patch.triangles[index]), corner_points(patch.triangles[index]), ids, q)) {
                return false;
            }
        }
    }
    return true;
}

// Refine and fair a patch given in polygon positions. Returns an empty patch
// when the result is not better than the flat lid or fails a check.
FairPatch smooth_patch(const PreparedLoop& loop, const std::vector<std::array<int, 3>>& lid,
                       const TriangleSoup& soup, const std::vector<int>& faces_at_rim,
                       const std::vector<int>& removed, const std::vector<int>& ignored,
                       HoleDiagnosis* info) {
    FairPatch patch;
    patch.rim = static_cast<int>(loop.ids.size());
    patch.points = loop.points;
    patch.triangles = lid;
    if (patch.rim <= 3) {
        return {};
    }
    std::unordered_map<int, int> local;
    for (int index = 0; index < patch.rim; ++index) {
        local[loop.ids[static_cast<std::size_t>(index)]] = index;
    }
    // Old neighbors of every rim vertex, and the mean length of its old edges.
    std::vector<std::vector<int>> ring_local(static_cast<std::size_t>(patch.rim));
    std::vector<std::vector<DVec3>> ring(static_cast<std::size_t>(patch.rim));
    std::vector<double> sigma(static_cast<std::size_t>(patch.rim), 0.0);
    std::vector<std::vector<int>> seen(static_cast<std::size_t>(patch.rim));
    for (const int face : faces_at_rim) {
        if (std::find(removed.begin(), removed.end(), face) != removed.end()) {
            continue;
        }
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (int corner = 0; corner < 3; ++corner) {
            const auto found = local.find(corners[static_cast<std::size_t>(corner)]);
            if (found == local.end()) {
                continue;
            }
            const std::size_t at = static_cast<std::size_t>(found->second);
            for (int step = 1; step < 3; ++step) {
                const int other = corners[static_cast<std::size_t>((corner + step) % 3)];
                if (std::find(seen[at].begin(), seen[at].end(), other) != seen[at].end()) {
                    continue;
                }
                seen[at].push_back(other);
                const DVec3 point = to_dvec(soup.vertices[static_cast<std::size_t>(other)]);
                sigma[at] += length(sub(point, patch.points[at]));
                const auto other_local = local.find(other);
                if (other_local != local.end()) {
                    ring_local[at].push_back(other_local->second);
                } else {
                    ring[at].push_back(point);
                }
            }
        }
    }
    for (int index = 0; index < patch.rim; ++index) {
        const std::size_t at = static_cast<std::size_t>(index);
        if (seen[at].empty()) {
            return {};
        }
        sigma[at] /= static_cast<double>(seen[at].size());
    }

    const double before = patch_worst_bend(patch, loop);
    constexpr double kDegrees = 180.0 / kPi;
    if (info != nullptr) {
        info->lid_bend = before * kDegrees;
    }
    refine_patch(patch, sigma, loop);
    if (static_cast<int>(patch.points.size()) == patch.rim) {
        if (info != nullptr) {
            info->smooth_note = "no new vertices";
        }
        return {};  // already as fine as the mesh around it
    }
    constexpr double kFold = 3.0 * kPi / 4.0;
    // First the smooth continuation (umbrella twice, rim included); if that
    // folds, the plain membrane (umbrella once, new vertices only), which
    // cannot overshoot.
    for (const bool with_rim : {true, false}) {
        FairPatch trial = patch;
        fair_patch(trial, ring_local, ring, with_rim);
        for (int pass = 0; pass < 3; ++pass) {
            relax_patch(trial, loop);
            improve_bends(trial, loop);
            fair_patch(trial, ring_local, ring, with_rim);
        }
        const double after = patch_worst_bend(trial, loop);
        const char* note = nullptr;
        if (!(after < before)) {
            note = "not smoother";
        } else if (after > kFold) {
            note = "folds over 135";
        } else if (!patch_is_clear(trial, loop, soup, ignored)) {
            note = "crosses mesh";
        }
        if (info != nullptr) {
            (with_rim ? info->smooth_bend : info->membrane_bend) = after * kDegrees;
            (with_rim ? info->smooth_note : info->membrane_note) = note != nullptr ? note : "used";
        }
        if (note == nullptr) {
            return trial;
        }
    }
    return {};
}

// --- Folded flaps on the rim ------------------------------------------------
//
// A rim spike (above) is one face with a corner that no other face uses. A
// scan can also leave a small flap at a hole: one to three faces that stand
// up from the surface or fold back over it. A patch has to meet the flap,
// and so it creases or turns into a spike however it is shaped. A flap is
// taken off only when the patch of the opened hole bends clearly less (see
// fill_small_holes); otherwise the hole keeps it.

constexpr int kMaxFlapFaces = 3;
constexpr int kMaxFlapFacesPerHole = 12;
constexpr double kFlapGain = 10.0 * kPi / 180.0;

// Faces at each vertex of a soup.
struct FacesAtVertex {
    std::vector<int> start;
    std::vector<int> faces;

    explicit FacesAtVertex(const TriangleSoup& soup) : start(soup.vertices.size() + 1, 0) {
        for (const std::array<int, 3>& face : soup.faces) {
            for (const int vertex : face) {
                ++start[static_cast<std::size_t>(vertex) + 1];
            }
        }
        for (std::size_t vertex = 1; vertex < start.size(); ++vertex) {
            start[vertex] += start[vertex - 1];
        }
        faces.resize(static_cast<std::size_t>(start.back()));
        std::vector<int> fill(start.begin(), start.end() - 1);
        for (int face = 0; face < static_cast<int>(soup.faces.size()); ++face) {
            for (const int vertex : soup.faces[static_cast<std::size_t>(face)]) {
                faces[static_cast<std::size_t>(fill[static_cast<std::size_t>(vertex)]++)] = face;
            }
        }
    }
    template <typename Visit>
    void each(int vertex, Visit visit) const {
        for (int at = start[static_cast<std::size_t>(vertex)]; at < start[static_cast<std::size_t>(vertex) + 1]; ++at) {
            visit(faces[static_cast<std::size_t>(at)]);
        }
    }
};

bool face_has(const std::array<int, 3>& face, int vertex) {
    return face[0] == vertex || face[1] == vertex || face[2] == vertex;
}

bool face_owns(const std::array<int, 3>& face, int from, int to) {
    for (std::size_t corner = 0; corner < 3; ++corner) {
        if (face[corner] == from && face[(corner + 1) % 3] == to) {
            return true;
        }
    }
    return false;
}

DVec3 soup_normal(const TriangleSoup& soup, int face) {
    const std::array<int, 3>& c = soup.faces[static_cast<std::size_t>(face)];
    const DVec3 a = to_dvec(soup.vertices[static_cast<std::size_t>(c[0])]);
    return cross(sub(to_dvec(soup.vertices[static_cast<std::size_t>(c[1])]), a),
                 sub(to_dvec(soup.vertices[static_cast<std::size_t>(c[2])]), a));
}

bool soup_thin(const TriangleSoup& soup, int face) {
    const std::array<int, 3>& c = soup.faces[static_cast<std::size_t>(face)];
    return thin_triangle(to_dvec(soup.vertices[static_cast<std::size_t>(c[0])]),
                         to_dvec(soup.vertices[static_cast<std::size_t>(c[1])]),
                         to_dvec(soup.vertices[static_cast<std::size_t>(c[2])]));
}

// The face that holds directed edge from -> to and is not in `gone`, or -1.
int owner_of(const TriangleSoup& soup, const FacesAtVertex& at, const std::unordered_set<int>& gone, int from,
             int to) {
    int found = -1;
    at.each(from, [&](int face) {
        if (found < 0 && gone.count(face) == 0 && face_owns(soup.faces[static_cast<std::size_t>(face)], from, to)) {
            found = face;
        }
    });
    return found;
}

struct RimFlaps {
    std::vector<int> faces;
    int flaps = 0;
    HalfedgeMesh::BoundaryLoop loop;  // the hole with the flaps taken off
};

// Find flaps on a hole: groups of one to three faces, joined by edges, with
// at least one face on the hole, where every edge to a face outside the
// group bends by more than 90 degrees (the group stands up from or folds
// back over the surface on every side). No face may be a sliver, touch a
// non-manifold edge or a vertex of another loop. Taking the flaps off must
// leave one simple loop. `gone` are the rim spikes already taken off.
bool find_rim_flaps(const HalfedgeMesh::BoundaryLoop& loop, int loop_index, const TriangleSoup& soup,
                    const FacesAtVertex& at, const std::vector<int>& vertex_loop, const std::vector<int>& spikes,
                    RimFlaps& result) {
    std::unordered_set<int> gone(spikes.begin(), spikes.end());
    // Hole edges as the old faces hold them, from -> to.
    std::unordered_map<int, int> hole;
    const std::size_t count = loop.vertices.size();
    for (std::size_t index = 0; index < count; ++index) {
        hole[loop.vertices[index]] = loop.vertices[(index + 1) % count];
    }
    const auto across = [&](int face, int a, int b, std::vector<int>& out) {
        out.clear();
        at.each(a, [&](int other) {
            if (other != face && face_has(soup.faces[static_cast<std::size_t>(other)], b)) {
                out.push_back(other);
            }
        });
    };
    const auto acceptable = [&](const std::vector<int>& group) {
        std::vector<int> others;
        for (const int face : group) {
            if (gone.count(face) != 0 || soup_thin(soup, face)) {
                return false;
            }
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (const int vertex : corners) {
                const int owner = vertex_loop[static_cast<std::size_t>(vertex)];
                if (owner >= 0 && owner != loop_index) {
                    return false;
                }
            }
            const DVec3 normal = soup_normal(soup, face);
            for (std::size_t corner = 0; corner < 3; ++corner) {
                across(face, corners[corner], corners[(corner + 1) % 3], others);
                if (others.size() > 1) {
                    return false;  // non-manifold edge
                }
                for (const int other : others) {
                    if (gone.count(other) != 0 ||
                        std::find(group.begin(), group.end(), other) != group.end()) {
                        continue;
                    }
                    if (soup_thin(soup, other) || !(dot(normal, soup_normal(soup, other)) < 0)) {
                        return false;
                    }
                }
            }
        }
        return true;
    };
    // The hole after taking `group` off, or false when it is not one loop.
    const auto opened = [&](const std::vector<int>& group, std::unordered_map<int, int>& edges) {
        edges = hole;
        std::vector<std::pair<int, int>> halfedges;
        for (const int face : group) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (std::size_t corner = 0; corner < 3; ++corner) {
                halfedges.push_back({corners[corner], corners[(corner + 1) % 3]});
            }
        }
        const auto has = [&](int from, int to) {
            return std::find(halfedges.begin(), halfedges.end(), std::make_pair(from, to)) != halfedges.end();
        };
        std::vector<std::pair<int, int>> added;
        for (const std::pair<int, int>& edge : halfedges) {
            const auto found = edges.find(edge.first);
            if (found != edges.end() && found->second == edge.second) {
                edges.erase(found);  // was on the hole, now inside it
            } else if (!has(edge.second, edge.first)) {
                added.push_back({edge.second, edge.first});  // the face across now borders the hole
            }
        }
        for (const std::pair<int, int>& edge : added) {
            if (!edges.emplace(edge.first, edge.second).second) {
                return false;  // a vertex would be on the hole twice
            }
        }
        if (edges.size() < 3) {
            return false;
        }
        int vertex = edges.begin()->first;
        for (std::size_t step = 0; step < edges.size(); ++step) {
            const auto next = edges.find(vertex);
            if (next == edges.end()) {
                return false;
            }
            vertex = next->second;
            if (vertex == edges.begin()->first && step + 1 != edges.size()) {
                return false;  // more than one loop
            }
        }
        return vertex == edges.begin()->first;
    };

    std::vector<int> chosen;
    std::unordered_map<int, int> edges;
    std::vector<int> near;
    for (std::size_t index = 0; index < count; ++index) {
        const int from = loop.vertices[index];
        const int to = loop.vertices[(index + 1) % count];
        const int seed = owner_of(soup, at, gone, from, to);
        if (seed < 0 || std::find(chosen.begin(), chosen.end(), seed) != chosen.end()) {
            continue;
        }
        // Candidate groups, smallest first.
        std::vector<std::vector<int>> groups{{seed}};
        const auto neighbors = [&](int face, std::vector<int>& out) {
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (std::size_t corner = 0; corner < 3; ++corner) {
                std::vector<int> list;
                across(face, corners[corner], corners[(corner + 1) % 3], list);
                for (const int other : list) {
                    if (gone.count(other) == 0 && std::find(out.begin(), out.end(), other) == out.end()) {
                        out.push_back(other);
                    }
                }
            }
        };
        std::vector<int> first;
        neighbors(seed, first);
        for (const int second : first) {
            groups.push_back({seed, second});
        }
        for (const int second : first) {
            std::vector<int> further = first;
            neighbors(second, further);
            for (const int third : further) {
                if (third != seed && third != second && third > second) {
                    groups.push_back({seed, second, third});
                }
            }
        }
        for (const std::vector<int>& group : groups) {
            if (static_cast<int>(group.size()) > kMaxFlapFaces ||
                static_cast<int>(chosen.size() + group.size()) > kMaxFlapFacesPerHole) {
                continue;
            }
            if (!acceptable(group)) {
                continue;
            }
            std::unordered_map<int, int> next;
            if (!opened(group, next)) {
                continue;
            }
            hole = std::move(next);
            for (const int face : group) {
                chosen.push_back(face);
                gone.insert(face);
            }
            ++result.flaps;
            break;
        }
    }
    if (chosen.empty()) {
        return false;
    }
    // Walk the opened hole, starting where the old walk started if it can.
    int start = hole.begin()->first;
    for (const int vertex : loop.vertices) {
        if (hole.count(vertex) != 0) {
            start = vertex;
            break;
        }
    }
    HalfedgeMesh::BoundaryLoop opened_loop;
    int vertex = start;
    for (std::size_t step = 0; step < hole.size(); ++step) {
        const int next = hole.at(vertex);
        const int owner = owner_of(soup, at, gone, vertex, next);
        if (owner < 0) {
            return false;
        }
        DVec3 normal = soup_normal(soup, owner);
        const double size = length(normal);
        if (!(size > 0)) {
            return false;
        }
        normal = scale(normal, 1.0 / size);
        opened_loop.vertices.push_back(vertex);
        opened_loop.neighbor_normals.push_back(Vec3{normal.x, normal.y, normal.z});
        opened_loop.perimeter += length(sub(to_dvec(soup.vertices[static_cast<std::size_t>(next)]),
                                            to_dvec(soup.vertices[static_cast<std::size_t>(vertex)])));
        vertex = next;
    }
    result.faces = std::move(chosen);
    result.loop = std::move(opened_loop);
    return true;
}

// --- Folded rim -------------------------------------------------------------
//
// Around some holes the old surface itself folds back: a layer of the scan
// lies flat over the surface beside the hole, or creases sharply along it.
// Such a fold is no small flap: it runs on into the surface, so it cannot
// be taken off as one, and any patch that meets it bends as sharply. The
// faces along the fold, near the hole, are taken off with the hole and the
// larger hole is patched, but only when that patch is clean and bends at
// least 10 degrees less (see fill_small_holes). Otherwise nothing changes.

// Normals more than 150 degrees apart: the faces lie nearly flat on each
// other, folded back.
constexpr double kRimFoldCosine = -0.86602540378443864676;  // cos(150 degrees)
constexpr int kMaxFoldFaces = 64;
constexpr int kFoldRings = 2;

// Why a set of faces taken off with a hole does not leave one simple loop.
enum class Opening {
    kOne,         // one simple loop, in `out`
    kPinched,     // the boundary passes a vertex twice: the set meets the
                  // rest only at a corner there
    kIsland,      // more than one loop: old faces left inside the set
    kOtherLoop,   // the loop would touch another hole or the outer edge
    kBroken,      // no face owns an edge, a normal is zero, under 3 edges
};

// The hole with `faces` taken off too, in `out`. For kPinched and kIsland,
// `trouble` gets the vertices where the boundary goes wrong: the pinch, or
// every vertex of the loops besides the hole's own.
Opening open_loop(const HalfedgeMesh::BoundaryLoop& loop, int loop_index, const std::vector<int>& faces,
                  const std::unordered_set<int>& gone, const TriangleSoup& soup, const FacesAtVertex& at,
                  const std::vector<int>& vertex_loop, HalfedgeMesh::BoundaryLoop& out, std::vector<int>& trouble) {
    trouble.clear();
    std::unordered_map<int, int> hole;
    const std::size_t count = loop.vertices.size();
    for (std::size_t index = 0; index < count; ++index) {
        hole[loop.vertices[index]] = loop.vertices[(index + 1) % count];
    }
    std::unordered_set<std::uint64_t> halfedges;
    const auto key = [](int from, int to) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(from)) << 32) | static_cast<std::uint32_t>(to);
    };
    for (const int face : faces) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (std::size_t corner = 0; corner < 3; ++corner) {
            halfedges.insert(key(corners[corner], corners[(corner + 1) % 3]));
        }
    }
    std::vector<std::pair<int, int>> added;
    for (const int face : faces) {
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int from = corners[corner];
            const int to = corners[(corner + 1) % 3];
            const auto found = hole.find(from);
            if (found != hole.end() && found->second == to) {
                hole.erase(found);
            } else if (halfedges.count(key(to, from)) == 0) {
                added.push_back({to, from});
            }
        }
    }
    for (const std::pair<int, int>& edge : added) {
        if (!hole.emplace(edge.first, edge.second).second) {
            trouble.push_back(edge.first);
        }
    }
    if (!trouble.empty()) {
        return Opening::kPinched;
    }
    if (hole.size() < 3) {
        return Opening::kBroken;
    }
    std::unordered_set<int> removed(gone.begin(), gone.end());
    removed.insert(faces.begin(), faces.end());
    int start = hole.begin()->first;
    for (const int vertex : loop.vertices) {
        if (hole.count(vertex) != 0) {
            start = vertex;
            break;
        }
    }
    out = HalfedgeMesh::BoundaryLoop{};
    std::unordered_set<int> visited;
    int vertex = start;
    for (std::size_t step = 0; step < hole.size(); ++step) {
        const auto next = hole.find(vertex);
        if (next == hole.end()) {
            return Opening::kBroken;
        }
        if (step > 0 && vertex == start) {
            for (const std::pair<const int, int>& edge : hole) {
                if (visited.count(edge.first) == 0) {
                    trouble.push_back(edge.first);
                }
            }
            std::sort(trouble.begin(), trouble.end());
            return Opening::kIsland;
        }
        visited.insert(vertex);
        const int owner_loop = vertex_loop[static_cast<std::size_t>(vertex)];
        if (owner_loop >= 0 && owner_loop != loop_index) {
            return Opening::kOtherLoop;
        }
        const int owner = owner_of(soup, at, removed, vertex, next->second);
        if (owner < 0) {
            return Opening::kBroken;
        }
        DVec3 normal = soup_normal(soup, owner);
        const double size = length(normal);
        if (!(size > 0)) {
            return Opening::kBroken;
        }
        normal = scale(normal, 1.0 / size);
        out.vertices.push_back(vertex);
        out.neighbor_normals.push_back(Vec3{normal.x, normal.y, normal.z});
        out.perimeter += length(sub(to_dvec(soup.vertices[static_cast<std::size_t>(next->second)]),
                                    to_dvec(soup.vertices[static_cast<std::size_t>(vertex)])));
        vertex = next->second;
    }
    return vertex == start ? Opening::kOne : Opening::kBroken;
}

// Takes a set of faces off with a hole so that one simple loop is left:
// where the boundary pinches at a corner, or old faces are left inside as
// an island, the old faces at those vertices go too, and again, until one
// loop is left or the set has more than kMaxFoldFaces faces. `faces` grows;
// `note` says what stopped it.
Opening close_up(const HalfedgeMesh::BoundaryLoop& loop, int loop_index, std::vector<int>& faces,
                 const std::unordered_set<int>& gone, const TriangleSoup& soup, const FacesAtVertex& at,
                 const std::vector<int>& vertex_loop, HalfedgeMesh::BoundaryLoop& out, const char*& note) {
    std::unordered_set<int> in_set(faces.begin(), faces.end());
    std::vector<int> trouble;
    note = "";
    for (;;) {
        const Opening result = open_loop(loop, loop_index, faces, gone, soup, at, vertex_loop, out, trouble);
        if (result != Opening::kPinched && result != Opening::kIsland) {
            note = result == Opening::kOtherLoop ? "touches another loop" : result == Opening::kBroken ? "no simple loop" : "";
            return result;
        }
        bool grew = false;
        for (const int vertex : trouble) {
            at.each(vertex, [&](int face) {
                if (gone.count(face) == 0 && in_set.insert(face).second) {
                    faces.push_back(face);
                    grew = true;
                }
            });
        }
        if (static_cast<int>(faces.size()) > kMaxFoldFaces) {
            note = result == Opening::kPinched ? "pinched, too many faces" : "island, too many faces";
            return result;
        }
        if (!grew) {
            note = result == Opening::kPinched ? "pinched" : "island";
            return result;
        }
    }
}

// Face sets to try taking off with a hole whose rim folds back: the faces
// within two rings of the rim that fold back over a neighbor (normals more
// than 150 degrees apart), joined by edges, starting from those at the rim;
// then that set grown by one and by two layers of faces within the two
// rings. Sets over kMaxFoldFaces are left out.
std::vector<std::vector<int>> fold_candidates(const HalfedgeMesh::BoundaryLoop& loop,
                                              const std::unordered_set<int>& gone, const TriangleSoup& soup,
                                              const FacesAtVertex& at, bool& too_many) {
    too_many = false;
    std::vector<int> ring;
    std::unordered_set<int> in_ring;
    std::unordered_set<int> first_ring;
    for (const int vertex : loop.vertices) {
        at.each(vertex, [&](int face) {
            if (gone.count(face) == 0 && in_ring.insert(face).second) {
                ring.push_back(face);
                first_ring.insert(face);
            }
        });
    }
    std::size_t begin = 0;
    for (int rings = 1; rings < kFoldRings; ++rings) {
        const std::size_t end = ring.size();
        for (std::size_t index = begin; index < end; ++index) {
            for (const int vertex : soup.faces[static_cast<std::size_t>(ring[index])]) {
                at.each(vertex, [&](int face) {
                    if (gone.count(face) == 0 && in_ring.insert(face).second) {
                        ring.push_back(face);
                    }
                });
            }
        }
        begin = end;
    }
    // Edge neighbors of a face, within the two rings.
    const auto neighbors = [&](int face, std::vector<int>& out) {
        out.clear();
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int b = corners[(corner + 1) % 3];
            at.each(corners[corner], [&](int other) {
                if (other != face && in_ring.count(other) != 0 &&
                    face_has(soup.faces[static_cast<std::size_t>(other)], b)) {
                    out.push_back(other);
                }
            });
        }
    };
    std::unordered_set<int> folded;
    std::vector<int> list;
    for (const int face : ring) {
        if (soup_thin(soup, face)) {
            continue;
        }
        const DVec3 normal = soup_normal(soup, face);
        neighbors(face, list);
        for (const int other : list) {
            if (soup_thin(soup, other)) {
                continue;
            }
            const DVec3 across = soup_normal(soup, other);
            if (dot(normal, across) < kRimFoldCosine * length(normal) * length(across)) {
                folded.insert(face);
                break;
            }
        }
    }
    std::vector<int> core;
    std::unordered_set<int> in_core;
    for (const int face : ring) {
        if (first_ring.count(face) != 0 && folded.count(face) != 0 && in_core.insert(face).second) {
            core.push_back(face);
        }
    }
    for (std::size_t index = 0; index < core.size(); ++index) {
        neighbors(core[index], list);
        for (const int other : list) {
            if (folded.count(other) != 0 && in_core.insert(other).second) {
                core.push_back(other);
            }
        }
    }
    std::vector<std::vector<int>> result;
    if (core.empty()) {
        return result;
    }
    too_many = static_cast<int>(core.size()) > kMaxFoldFaces;
    std::vector<int> current = core;
    std::unordered_set<int> in_current(core.begin(), core.end());
    for (int layer = 0; layer < 6; ++layer) {
        if (static_cast<int>(current.size()) > kMaxFoldFaces) {
            break;
        }
        result.push_back(current);
        const std::size_t size = current.size();
        for (std::size_t index = 0; index < size; ++index) {
            neighbors(current[index], list);
            for (const int other : list) {
                if (in_current.insert(other).second) {
                    current.push_back(other);
                }
            }
        }
        if (current.size() == size) {
            break;
        }
    }
    return result;
}

// Numbers about the old faces around a hole, for HoleDiagnosis: slivers on
// the rim, edges within two rings of it that bend over 90 degrees, and the
// pieces those edges cut the faces at the hole into. `found` is the loop as
// found, `loop` with the rim spikes taken off.
void describe_rim(const HalfedgeMesh::BoundaryLoop& found, const HalfedgeMesh::BoundaryLoop& loop,
                  const std::vector<int>& spikes, const TriangleSoup& soup, const FacesAtVertex& at,
                  HoleDiagnosis& info) {
    const std::unordered_set<int> gone(spikes.begin(), spikes.end());
    std::array<double, 3> sum{};
    for (const int vertex : found.vertices) {
        const Vec3& p = soup.vertices[static_cast<std::size_t>(vertex)];
        sum[0] += p.x;
        sum[1] += p.y;
        sum[2] += p.z;
    }
    const double count = static_cast<double>(std::max<std::size_t>(found.vertices.size(), 1));
    info.center = {sum[0] / count, sum[1] / count, sum[2] / count};

    std::vector<int> ring;  // faces at the rim, then faces at their corners
    std::unordered_set<int> in_ring;
    for (const int vertex : loop.vertices) {
        at.each(vertex, [&](int face) {
            if (gone.count(face) == 0 && in_ring.insert(face).second) {
                ring.push_back(face);
                info.rim_slivers += soup_thin(soup, face) ? 1 : 0;
            }
        });
    }
    const std::size_t first_ring = ring.size();
    for (std::size_t index = 0; index < first_ring; ++index) {
        for (const int vertex : soup.faces[static_cast<std::size_t>(ring[index])]) {
            at.each(vertex, [&](int face) {
                if (gone.count(face) == 0 && in_ring.insert(face).second) {
                    ring.push_back(face);
                }
            });
        }
    }
    std::unordered_map<int, int> slot;
    for (std::size_t index = 0; index < ring.size(); ++index) {
        slot[ring[index]] = static_cast<int>(index);
    }
    std::vector<int> parent(ring.size());
    for (std::size_t index = 0; index < ring.size(); ++index) {
        parent[index] = static_cast<int>(index);
    }
    const auto find = [&parent](int item) {
        while (parent[static_cast<std::size_t>(item)] != item) {
            parent[static_cast<std::size_t>(item)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(item)])];
            item = parent[static_cast<std::size_t>(item)];
        }
        return item;
    };
    for (std::size_t index = 0; index < ring.size(); ++index) {
        const int face = ring[index];
        const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
        const DVec3 normal = soup_normal(soup, face);
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const int a = corners[corner];
            const int b = corners[(corner + 1) % 3];
            at.each(a, [&](int other) {
                if (other <= face || !face_has(soup.faces[static_cast<std::size_t>(other)], b)) {
                    return;
                }
                const auto other_slot = slot.find(other);
                if (other_slot == slot.end()) {
                    return;
                }
                const double angle = dihedral_angle(normal, soup_normal(soup, other)) * 180.0 / kPi;
                if (angle > 90) {
                    ++info.fold_edges;
                    info.max_fold = std::max(info.max_fold, angle);
                } else {
                    parent[static_cast<std::size_t>(find(static_cast<int>(index)))] = find(other_slot->second);
                }
            });
        }
    }
    // Pieces that hold a face on the hole.
    std::unordered_map<int, int> size;
    for (std::size_t index = 0; index < ring.size(); ++index) {
        ++size[find(static_cast<int>(index))];
    }
    std::unordered_set<int> at_hole;
    const std::size_t edges = loop.vertices.size();
    for (std::size_t index = 0; index < edges; ++index) {
        const int owner = owner_of(soup, at, gone, loop.vertices[index], loop.vertices[(index + 1) % edges]);
        const auto owner_slot = owner >= 0 ? slot.find(owner) : slot.end();
        if (owner_slot != slot.end()) {
            at_hole.insert(find(owner_slot->second));
        }
    }
    for (const int root : at_hole) {
        info.pieces.push_back(size[root]);
    }
    std::sort(info.pieces.begin(), info.pieces.end());
    if (info.pieces.size() > 5) {
        info.pieces.resize(5);
    }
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
    const int original_vertices = static_cast<int>(original.vertices.size());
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
            // Indices from the original vertex count on are this patch's
            // new vertices, in order.
            const int first_new = mesh.vertex_count();
            for (const Vec3& point : patches[patch].new_vertices) {
                mesh.add_vertex(point);
            }
            const auto id_of = [&](int vertex) {
                return vertex < original_vertices ? remap[static_cast<std::size_t>(vertex)]
                                                  : first_new + vertex - original_vertices;
            };
            for (const std::array<int, 3>& triangle : patches[patch].triangles) {
                // A dropped vertex maps to -1, which add_triangle rejects.
                if (!mesh.add_triangle(id_of(triangle[0]), id_of(triangle[1]), id_of(triangle[2]))) {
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
    const FacesAtVertex faces_at(soup);
    std::vector<int> vertex_loop(positions.size(), -1);
    for (int index = 0; index < report.boundary_loops_found; ++index) {
        for (const int vertex : loops[static_cast<std::size_t>(index)].vertices) {
            vertex_loop[static_cast<std::size_t>(vertex)] = index;
        }
    }

    // A patch for one hole, given the faces that go with it. `bend` is its
    // sharpest bend (pi when it cannot be measured) and `clear` whether it
    // was checked not to fold or cross the mesh.
    struct HolePlan {
        detail::HolePatch patch;
        bool ok = false;
        bool clear = false;
        double bend = kPi;
        HoleDiagnosis info;
    };
    const auto plan = [&](const HalfedgeMesh::BoundaryLoop& loop, const std::vector<int>& removed, bool check) {
        HolePlan result;
        result.patch.spike_faces = removed;
        PreparedLoop prepared = prepare_loop(loop, positions);
        prepared.existing_edges = &mesh_edges;
        const int count = static_cast<int>(prepared.ids.size());
        const std::unordered_set<int> gone(removed.begin(), removed.end());
        if (count > 3) {
            // Polygon edge i runs ids[i] -> ids[i + 1]; the old face across
            // holds it the other way.
            prepared.edge_trusted.assign(static_cast<std::size_t>(count), 1);
            for (int at = 0; at < count; ++at) {
                const int owner = owner_of(soup, faces_at, gone, prepared.ids[static_cast<std::size_t>((at + 1) % count)],
                                           prepared.ids[static_cast<std::size_t>(at)]);
                prepared.edge_trusted[static_cast<std::size_t>(at)] = owner >= 0 && !soup_thin(soup, owner) ? 1 : 0;
            }
        }
        std::vector<std::array<int, 3>>& triangles = result.patch.triangles;
        triangles = triangulate_loop(prepared);
        if (triangles.empty()) {
            // The loop folds over itself along its average normal. Try again
            // without that normal, and keep the result only if it is clean.
            const std::vector<std::array<int, 3>> relaxed = triangulate_loop_relaxed(prepared);
            if (!relaxed.empty() && check_relaxed_patch(prepared, relaxed, soup, removed)) {
                for (const std::array<int, 3>& t : relaxed) {
                    triangles.push_back({prepared.ids[static_cast<std::size_t>(t[0])],
                                         prepared.ids[static_cast<std::size_t>(t[1])],
                                         prepared.ids[static_cast<std::size_t>(t[2])]});
                }
                result.clear = true;
            }
        }
        if (triangles.empty()) {
            return result;
        }
        result.ok = true;
        result.info.result = "lid";
        result.info.faces_added = static_cast<int>(triangles.size());
        if (count <= 3) {
            return result;
        }
        FairPatch shape;
        shape.rim = count;
        shape.points = prepared.points;
        std::unordered_map<int, int> position_of;
        for (int at = 0; at < count; ++at) {
            position_of[prepared.ids[static_cast<std::size_t>(at)]] = at;
        }
        for (const std::array<int, 3>& t : triangles) {
            shape.triangles.push_back({position_of.at(t[0]), position_of.at(t[1]), position_of.at(t[2])});
        }
        // Add interior vertices and let the patch follow the surface.
        std::vector<int> faces_at_rim;
        for (const int vertex : loop.vertices) {
            faces_at.each(vertex, [&](int face) { faces_at_rim.push_back(face); });
        }
        std::sort(faces_at_rim.begin(), faces_at_rim.end());
        faces_at_rim.erase(std::unique(faces_at_rim.begin(), faces_at_rim.end()), faces_at_rim.end());
        // Faces the clean check passes over: those taken off, slivers at the
        // rim, and the faces next to them. A sliver folded over its neighbor
        // puts a rim corner a hair inside that neighbor, so any patch from
        // that corner overlaps the neighbor by the sliver's width.
        std::vector<int> ignored = removed;
        for (const int face : faces_at_rim) {
            if (gone.count(face) != 0 || !soup_thin(soup, face)) {
                continue;
            }
            ignored.push_back(face);
            const std::array<int, 3>& corners = soup.faces[static_cast<std::size_t>(face)];
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const int from = corners[corner];
                const int to = corners[(corner + 1) % 3];
                faces_at.each(from, [&](int other) {
                    if (other != face && face_has(soup.faces[static_cast<std::size_t>(other)], to)) {
                        ignored.push_back(other);
                    }
                });
            }
        }
        FairPatch smooth = smooth_patch(prepared, shape.triangles, soup, faces_at_rim, removed, ignored, &result.info);
        if (!smooth.triangles.empty()) {
            const int base = static_cast<int>(positions.size());
            const auto id_of = [&](int at) {
                return at < smooth.rim ? prepared.ids[static_cast<std::size_t>(at)] : base + at - smooth.rim;
            };
            triangles.clear();
            for (const std::array<int, 3>& t : smooth.triangles) {
                triangles.push_back({id_of(t[0]), id_of(t[1]), id_of(t[2])});
            }
            for (std::size_t at = static_cast<std::size_t>(smooth.rim); at < smooth.points.size(); ++at) {
                const DVec3& point = smooth.points[at];
                result.patch.new_vertices.push_back(Vec3{point.x, point.y, point.z});
            }
            shape = std::move(smooth);
            result.clear = true;
            result.info.result = result.info.smooth_note == "used" ? "smooth" : "membrane";
        }
        result.bend = patch_worst_bend(shape, prepared);
        result.info.faces_added = static_cast<int>(triangles.size());
        result.info.vertices_added = static_cast<int>(result.patch.new_vertices.size());
        if (check && !result.clear) {
            result.clear = result.bend <= 3.0 * kPi / 4.0 && patch_is_clear(shape, prepared, soup, ignored);
        }
        return result;
    };

    for (int index = 0; index < report.boundary_loops_found; ++index) {
        const char*& reason = reasons[static_cast<std::size_t>(index)];
        if (reason != nullptr) {
            continue;
        }
        HalfedgeMesh::BoundaryLoop loop = loops[static_cast<std::size_t>(index)];
        std::vector<int> spikes;
        if (loop.vertices.size() > 3) {
            spikes = strip_folded_spikes(loop, soup, rim_faces);
        }
        HolePlan best = plan(loop, spikes, false);
        const double plan_bend_of_lid = best.bend;
        HoleDiagnosis info = best.info;
        info.edges = static_cast<int>(loops[static_cast<std::size_t>(index)].vertices.size());
        describe_rim(loops[static_cast<std::size_t>(index)], loop, spikes, soup, faces_at, info);
        if (!best.ok) {
            info.result = "cannot triangulate";
            report.hole_diagnoses.push_back(std::move(info));
            reason = "cannot triangulate boundary";
            continue;
        }
        // A flap on the rim: patch the hole without it, and keep that only
        // when it is clean and bends clearly less.
        RimFlaps flaps;
        info.flap_note = loop.vertices.size() > 3 ? "none found" : "not tried";
        if (loop.vertices.size() > 3 &&
            find_rim_flaps(loop, index, soup, faces_at, vertex_loop, spikes, flaps)) {
            info.flaps_found = flaps.flaps;
            std::vector<int> removed = spikes;
            removed.insert(removed.end(), flaps.faces.begin(), flaps.faces.end());
            HolePlan opened = plan(flaps.loop, removed, true);
            if (!opened.ok) {
                info.flap_note = "cannot triangulate without them";
            } else {
                info.opened_bend = opened.bend * 180.0 / kPi;
                if (!opened.clear) {
                    info.flap_note = "not clean without them";
                } else if (!(opened.bend < best.bend - kFlapGain)) {
                    info.flap_note = "not 10 degrees better";
                } else {
                    info.flap_note = "used";
                    info.result = "opened";
                    info.faces_added = opened.info.faces_added;
                    info.vertices_added = opened.info.vertices_added;
                    opened.patch.flap_faces = static_cast<int>(flaps.faces.size());
                    opened.patch.flaps = flaps.flaps;
                    best = std::move(opened);
                }
            }
        }
        // The rim folds back: take the faces along the fold off with the
        // hole, when the larger hole then gets a clean patch that bends
        // clearly less. The plan that bends least wins.
        info.fold_note = loop.vertices.size() > 3 ? "none found" : "not tried";
        if (loop.vertices.size() > 3) {
            const std::unordered_set<int> gone(spikes.begin(), spikes.end());
            bool too_many = false;
            const std::vector<std::vector<int>> candidates = fold_candidates(loop, gone, soup, faces_at, too_many);
            if (too_many) {
                info.fold_note = "too many faces";
            }
            const double baseline = plan_bend_of_lid;
            bool tried = false;
            for (const std::vector<int>& candidate : candidates) {
                std::vector<int> faces = candidate;
                HalfedgeMesh::BoundaryLoop opened_loop;
                const char* why = "";
                if (close_up(loop, index, faces, gone, soup, faces_at, vertex_loop, opened_loop, why) != Opening::kOne) {
                    if (!tried) {
                        info.fold_note = why;
                    }
                    continue;
                }
                const int edges = static_cast<int>(opened_loop.vertices.size());
                if (edges > max_boundary_edges || edges > kMaxBoundaryEdges) {
                    if (!tried) {
                        info.fold_note = "loop over the limit";
                    }
                    continue;
                }
                tried = true;
                std::vector<int> removed = spikes;
                removed.insert(removed.end(), faces.begin(), faces.end());
                HolePlan trimmed = plan(opened_loop, removed, true);
                const double bend = trimmed.ok ? trimmed.bend * 180.0 / kPi : -1;
                if (info.folded_bend < 0 || (bend >= 0 && bend < info.folded_bend)) {
                    info.folded_bend = bend;
                    info.fold_faces = static_cast<int>(faces.size());
                }
                if (!trimmed.ok) {
                    info.fold_note = info.fold_note == "used" ? info.fold_note : "cannot triangulate";
                    continue;
                }
                if (!trimmed.clear) {
                    if (info.fold_note != "used") {
                        info.fold_note = "not clean";
                    }
                    continue;
                }
                if (!(trimmed.bend < baseline - kFlapGain) || !(trimmed.bend < best.bend)) {
                    if (info.fold_note != "used") {
                        info.fold_note = "not 10 degrees better";
                    }
                    continue;
                }
                info.fold_note = "used";
                info.result = "trimmed";
                info.folded_bend = bend;
                info.fold_faces = static_cast<int>(faces.size());
                info.faces_added = trimmed.info.faces_added;
                info.vertices_added = trimmed.info.vertices_added;
                trimmed.patch.flap_faces = 0;
                trimmed.patch.flaps = 0;
                trimmed.patch.fold_faces = static_cast<int>(faces.size());
                best = std::move(trimmed);
            }
        }
        report.hole_diagnoses.push_back(std::move(info));
        patches.push_back(std::move(best.patch));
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
        report.rim_spike_faces_removed +=
            static_cast<int>(patches[patch].spike_faces.size()) - patches[patch].flap_faces - patches[patch].fold_faces;
        report.rim_flaps_removed += patches[patch].flaps;
        report.rim_flap_faces_removed += patches[patch].flap_faces;
        report.rim_folds_removed += patches[patch].fold_faces > 0 ? 1 : 0;
        report.rim_fold_faces_removed += patches[patch].fold_faces;
        report.vertices_added += static_cast<int>(patches[patch].new_vertices.size());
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
