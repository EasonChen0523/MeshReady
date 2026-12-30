#pragma once

#include "meshready/halfedge_mesh.hpp"

#include <array>
#include <string>
#include <vector>

namespace meshready {

// One boundary loop that was not filled.
struct SkippedBoundary {
    int edge_count = 0;
    std::string reason;
};

// A thin strip of faces that fill_small_holes removed between a hole it
// could not triangulate and the outer boundary next to it. The hole then
// joins the outer boundary. min and max bound the removed faces.
struct EdgeStrip {
    int hole_edges = 0;
    int faces = 0;
    std::array<double, 3> min{};
    std::array<double, 3> max{};
};

// What fill_small_holes saw at one hole it tried to fill, for diagnosis.
// Angles are in degrees, -1 when not measured. It changes nothing.
struct HoleDiagnosis {
    int edges = 0;                    // boundary edges as found
    std::array<double, 3> center{};   // mean of the rim vertices, file units
    std::string result;               // "smooth", "membrane", "lid", "opened", "trimmed" or "cannot triangulate"
    int faces_added = 0;              // faces of the patch that was planned
    int vertices_added = 0;
    double lid_bend = -1;             // sharpest bend of the flat lid
    double smooth_bend = -1;          // of the smooth patch (umbrella twice)
    std::string smooth_note;          // "used", "not smoother", "folds over 135", "crosses mesh", ...
    double membrane_bend = -1;        // of the membrane patch (umbrella once)
    std::string membrane_note;
    int rim_slivers = 0;              // old faces at the rim under 5% height
    int fold_edges = 0;               // edges within two rings of the rim bending over 90 degrees
    double max_fold = 0;              // sharpest bend between two old faces there
    std::vector<int> pieces;          // faces in each piece at the hole when cut at those edges, smallest first, at most 5
    int flaps_found = 0;
    double opened_bend = -1;          // of the patch without the flaps
    std::string flap_note;            // "none found", "used", "not 10 degrees better", ...
    int fold_faces = 0;               // faces along a fold of the rim tried (or taken) off
    double folded_bend = -1;          // of the patch without them
    std::string fold_note;            // "none found", "used", "not clean", "no simple loop", ...
};

// Result of one repair pass. Each pass fills only the counters it owns:
// weld_duplicate_points fills vertices_merged, faces_removed,
// duplicate_faces_removed, opposite_face_pairs_kept and weld_epsilon,
// fill_small_holes fills the hole counters,
// remove_small_components fills components_removed and faces_removed, and
// fix_non_manifold fills non_manifold_edges_fixed. The rest stay zero.
struct RepairReport {
    int max_boundary_edges = 0;
    int boundary_loops_found = 0;
    int holes_filled = 0;
    int holes_skipped = 0;
    int faces_added = 0;
    int vertices_added = 0;
    // Folded rim faces deleted from holes that were filled (see
    // fill_small_holes). A hole that stays open keeps its faces and does not
    // count here.
    int rim_spike_faces_removed = 0;
    // Small flaps (one to three faces folded up or back on every side) taken
    // off holes that were filled, when the patch bends clearly less without
    // them (see fill_small_holes), and the faces in them.
    int rim_flaps_removed = 0;
    int rim_flap_faces_removed = 0;
    // Holes whose rim folded back and that were opened past the fold, and
    // the faces taken off for that (see fill_small_holes).
    int rim_folds_removed = 0;
    int rim_fold_faces_removed = 0;
    // Holes that could not be triangulated and were opened into the outer
    // boundary by removing the thin strip of faces between them (see
    // fill_small_holes). Such a hole is neither filled nor skipped.
    int edge_strips_removed = 0;
    int edge_strip_faces_removed = 0;
    std::vector<EdgeStrip> edge_strips;
    // One entry per hole that a patch was planned for, in loop order.
    std::vector<HoleDiagnosis> hole_diagnoses;
    // True when the largest boundary loop is still present in the mesh
    // after repair. Despite the name, this does not necessarily mean the
    // loop was deliberately preserved: it is also true when the largest
    // loop was skipped for exceeding max_boundary_edges (or for another
    // skip reason). It is false when there were no boundary loops, and
    // when the largest loop itself was filled. The field keeps its
    // historical name for compatibility; read it as "largest boundary
    // remaining".
    bool largest_boundary_preserved = false;
    // Loops left open because each is the outer boundary of its connected
    // component. An outer boundary broken by non-manifold edges is not a
    // loop that could be filled and is not counted.
    int outer_boundaries_kept = 0;
    std::vector<SkippedBoundary> skipped;

    int components_removed = 0;
    int faces_removed = 0;
    int non_manifold_edges_fixed = 0;
    int vertices_merged = 0;
    // Repeated faces deleted after welding: same three vertices, same facing
    // as an earlier face. Not part of faces_removed.
    int duplicate_faces_removed = 0;
    // Vertex triples left with one face in each facing after welding.
    int opposite_face_pairs_kept = 0;
    double weld_epsilon = 0;
};

// Default distance (in mesh units) at or below which two vertices count as
// near-duplicates. MeshReady does not know the unit; intraoral scans are
// normally in millimetres, where 1e-4 is 0.1 micrometres: far below scan
// accuracy and margin-line precision, but above the float32 quantization
// step at typical scan coordinates (about 4e-6 to 8e-6 mm), so vertices
// that only differ by float32 rounding are still caught. Callers repairing
// scanner stitching gaps pass a larger epsilon explicitly.
inline constexpr double kDefaultDuplicateEpsilon = 1e-4;

// An epsilon is judged against the median edge length of the mesh, because the
// file does not say which unit it uses. The default suits millimetres; on a
// scan stored in metres it can be longer than the edges, and welding would
// merge the whole surface into one point.
//
// Above kLargeEpsilonEdgeRatio of the median, shorter-than-usual edges start
// to collapse: Large, a warning. Above kMaxEpsilonEdgeRatio, chains of ordinary
// neighbors merge: TooLarge, and weld_duplicate_points refuses. A mesh without
// an edge longer than zero (a point cloud) has no scale to compare with and is
// always Ok.
inline constexpr double kLargeEpsilonEdgeRatio = 0.1;
inline constexpr double kMaxEpsilonEdgeRatio = 0.5;
enum class EpsilonCheck { Ok, Large, TooLarge };
const char* to_string(EpsilonCheck check);  // "ok", "large" or "too_large"
EpsilonCheck check_duplicate_epsilon(double epsilon, double median_edge_length);

// Read-only duplicate-point diagnosis of a mesh as loaded. Counts cover
// every vertex in the mesh, including vertices no face uses. Note that STL
// import already welds exact positions, so an STL input normally reports
// zero exact duplicates; PLY import keeps stored indices, so PLY seams and
// duplicated scan points show up here.
//
// exact_duplicate_groups counts positions shared by two or more vertices;
// exact_duplicate_vertices counts the redundant vertices beyond the first
// at each such position (the number an exact weld would merge away).
// near_duplicate_groups counts epsilon-clusters that join two or more
// distinct exact positions; near_duplicate_vertices counts the additional
// vertices an epsilon weld would merge beyond the exact ones. Clusters are
// transitive (chaining): points linked by a chain of within-epsilon steps
// form one cluster even when the ends are farther than epsilon apart.
struct DuplicatePointDiagnosis {
    double epsilon = kDefaultDuplicateEpsilon;
    int exact_duplicate_groups = 0;
    int exact_duplicate_vertices = 0;
    int near_duplicate_groups = 0;
    int near_duplicate_vertices = 0;
    // Median length of the face edges that are longer than zero, or 0 when
    // there are none. When epsilon_check is TooLarge, the near counts are
    // mostly ordinary neighbors rather than duplicates.
    double median_edge_length = 0;
    EpsilonCheck epsilon_check = EpsilonCheck::Ok;
};

// Diagnose duplicate points without modifying the mesh. Throws
// std::invalid_argument when epsilon is negative or not finite. Uses a spatial
// hash grid, not a pairwise scan, also when many vertices share one position
// or lie within one epsilon.
DuplicatePointDiagnosis diagnose_duplicate_points(const HalfedgeMesh& mesh,
                                                  double epsilon = kDefaultDuplicateEpsilon);

// Merge vertices that share a position (epsilon == 0) or lie within
// epsilon of each other, then rebuild the mesh. Each cluster keeps the
// position of its lowest-index vertex exactly; other vertices move to it.
// Faces whose corners collapse to a repeated vertex are dropped and counted
// in faces_removed (and added to the skipped-degenerate tally). Vertices no
// face uses are kept unless they merge into another vertex. A mesh with
// nothing to merge and no repeated face is left unchanged. Throws
// std::invalid_argument when epsilon is negative or not finite, and when it is
// TooLarge for this mesh (see check_duplicate_epsilon); the mesh is then left
// unchanged.
//
// Repeated faces are dropped afterwards. Two faces repeat each other when
// they use the same three vertices with the same facing (the same cyclic
// order); the first one stays and the others count in
// duplicate_faces_removed. Otherwise two coincident surfaces would leave
// every edge non-manifold, and fix_non_manifold would tear them into loose
// triangles. Repeats that the input already had are dropped too, so a file
// gives the same result whether its points were joined on load (STL) or here.
//
// Two faces on the same vertices with opposite facing are not repeats, and
// both stay (one of each, counted in opposite_face_pairs_kept). They are the
// two sides of a thin sheet, or the wall between two touching solids. Keeping
// one side would leave a sheet with an arbitrary facing, and deleting both
// would delete the sheet, so this pass does not choose.
//
// Welding is opt-in because duplicated vertices are sometimes intentional:
// a PLY seam keeps two vertices at one position for UV or normal splits,
// and welding destroys that split. Diagnosis is always safe; this pass is
// not. Callers run it before remove_small_components, fix_non_manifold and
// fill_small_holes, so later passes see the welded topology (a seam that
// looked like two components and two boundary loops becomes one of each).
RepairReport weld_duplicate_points(HalfedgeMesh& mesh,
                                   double epsilon = kDefaultDuplicateEpsilon);

// Largest boundary loop accepted for hole filling, in edges. The CLI, the
// viewer, and the WebAssembly entry point all reject larger values, and the
// dynamic program below refuses to triangulate longer loops, so no caller
// can make triangulation run in O(n^3) time on an unbounded n. Loops longer
// than this are reported as "boundary too long to triangulate".
inline constexpr int kMaxBoundaryEdges = 512;

// Fill boundary loops that have at most max_boundary_edges edges.
//
// Closed loops are found with the half-edge walk and judged separately in each
// connected component (faces joined by shared edges). The largest boundary of
// a component, by bounding-box diagonal, is its outer boundary when closing it
// would take more than a quarter of the area of the rest of the component:
// its faces, plus its other openings closed. It is then kept open. Otherwise
// the piece is closed apart from its holes, and every loop is a hole. The
// number of edges does not matter for this, only for max_boundary_edges.
//
// Where the largest boundary is broken by non-manifold edges, any other loop
// over the same area limit is kept open too, because it cannot be told which
// of them is the outer boundary. Loops that touch a non-manifold edge or
// vertex are skipped. fill_outer_boundaries turns the classification off and
// treats every loop as a hole; all other limits still apply.
//
// Folded rim spikes are removed from each hole that is filled: a face with a rim corner no other face uses, whose normal differs by
// more than 135 degrees from the face it hangs from. Faces that are flat, or
// bent less than that, stay, however thin they are. So does a triangle too thin
// for its normal to be trusted (height under 1/1000 of its longest edge), and
// a face whose neighbor has no other face attached, so a component is never
// used up. Each removal shortens the loop by one edge, down to three, and the
// unused tip vertex is dropped. The count is rim_spike_faces_removed. If the
// hole is then skipped or its patch cannot be inserted, its spikes stay.
//
// A patch triangle may not use an edge the mesh already has as a diagonal;
// such a patch could not be inserted.
//
// Each filled loop is reversed to match the winding of the neighboring faces
// and triangulated with a Liepa 2003 style minimum-area / dihedral-weighted
// dynamic program. A fan is used when that program cannot cover the polygon.
// When both fail, the loop folds over itself along its average normal; it is
// triangulated again by smallest worst dihedral angle, then area, and that
// patch is used only if no triangle folds back over a neighbor by more than
// 135 degrees and no triangle passes through another or through the mesh.
//
// A hole that still cannot be triangulated is opened into the outer
// boundary when only a thin strip of faces separates the two. Counting
// steps along mesh edges, a corner belongs to the strip when its steps to
// the hole plus its steps to the outer boundary are at most the strip width,
// tried from 1 to 3 (the narrowest that works is used). The strip is the
// faces with all corners in it, reached from the hole, and must touch the
// outer boundary; it holds at most four faces per hole edge (16 at least).
// The strip is removed only if that leaves one loop fewer, the same number
// of pieces and no new non-manifold geometry; otherwise the hole is kept
// and skipped as before. Corners left without a face are dropped.
//
// TODO(repair): Liepa 2003 also refines new triangles to the surrounding edge
// length and fairs only the new interior vertices. This pass does neither, so
// vertices_added stays 0 and existing vertices are not moved.
//
// Running the fill again normally adds nothing: outer boundaries are recognized
// by shape, not by how many loops are left. The one exception is a piece right
// at the area limit, because a curved patch can be larger than the opening it
// was measured by.
RepairReport fill_small_holes(HalfedgeMesh& mesh, int max_boundary_edges,
                              bool fill_outer_boundaries = false);

// Per-face `added` flags for a mesh that fill_small_holes has just repaired:
// 1 for each face the pass appended, 0 for every other face, in to_soup()
// face order. fill_report is the report that call returned; a default report
// (no filling) gives all zeros. New faces are always the last faces_added
// faces. Do not derive them from a face count taken before the pass: rim
// spike removal deletes faces first, so that count can point too far along,
// or past the end. Throws std::invalid_argument when faces_added is negative
// or larger than the mesh, which means the report belongs to another mesh.
std::vector<unsigned char> added_face_flags(const HalfedgeMesh& mesh,
                                            const RepairReport& fill_report);

// Remove small connected components.
//
// When keep_largest is true, keep only the component with the most faces
// (break ties by the lowest face index) and remove every other component.
// When keep_largest is false, remove each component whose face count is
// strictly less than min_faces, so min_faces <= 1 removes nothing. Drop
// vertices that belonged only to removed faces. Set components_removed and
// faces_removed. An empty mesh is returned unchanged; removing every
// component leaves an empty mesh, which is not an error.
//
// The mesh is rebuilt with from_soup(), so kept faces keep their relative
// order and the half-edge structure, twins, and degenerate-face tally are
// rebuilt from scratch. Callers run this pass after weld_duplicate_points and
// before fix_non_manifold and fill_small_holes.
RepairReport remove_small_components(HalfedgeMesh& mesh, int min_faces, bool keep_largest);

// Make every edge incident to at most two oppositely oriented faces.
//
// Algorithm: for each original vertex, partition its incident faces into
// umbrellas connected only by manifold edges incident to that vertex.
// Non-manifold edges never link faces, so the faces on a non-manifold edge
// land in different umbrellas, as do the faces around a pinched vertex
// (several umbrellas meeting at one vertex with no non-manifold edge).
// Each umbrella gets its own copy of the vertex, with the same coordinates,
// and the mesh is rebuilt with from_soup(..., weld=false), so the
// half-edge structure and twins are rebuilt from scratch. Faces are never
// deleted.
//
// Invariants: face count is unchanged; the multiset of vertex coordinates
// is unchanged except for duplicated coordinates; the vertex count grows
// exactly by the number of extra copies; an empty mesh is a no-op; a mesh
// whose vertices all have a single umbrella (tetrahedron, cube) is
// unchanged; after a successful pass non_manifold_edges() is empty, and a
// second call is a no-op. The pass is repeated (at most 5 times) while it
// makes progress, in case one split exposes another; if non-manifold edges
// still remain afterwards, non_manifold_edges_fixed counts only the edges
// actually removed, and the mesh is left in the best state reached.
// Set non_manifold_edges_fixed to the number of non-manifold edges removed
// (the input count when the mesh is fully fixed).
RepairReport fix_non_manifold(HalfedgeMesh& mesh);

}  // namespace meshready
