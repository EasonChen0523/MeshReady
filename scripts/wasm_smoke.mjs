// Load the Emscripten module and repair synthetic meshes in Node.
// Usage: node scripts/wasm_smoke.mjs [path/to/meshready.js]

import { copyFileSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "..");
const jsSource = path.resolve(process.argv[2] || path.join(root, "viewer/wasm/meshready.js"));
const wasmSource = jsSource.replace(/\.js$/, ".wasm");

function assert(condition, message) {
    if (!condition) {
        throw new Error(message);
    }
}

function binaryStl(triangles) {
    const bytes = new Uint8Array(84 + 50 * triangles.length);
    const view = new DataView(bytes.buffer);
    view.setUint32(80, triangles.length, true);
    triangles.forEach((corners, face) => {
        corners.flat().forEach((value, index) => {
            view.setFloat32(84 + 50 * face + 12 + 4 * index, value, true);
        });
    });
    return bytes;
}

function triangleStl() {
    return binaryStl([[[0, 0, 0], [1, 0, 0], [0, 1, 0]]]);
}

// Octahedron without one face: closed apart from a three-edge hole.
function openOctahedronStl() {
    const [px, nx, py, ny, pz, nz] = [[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]];
    return binaryStl([
        [py, nx, pz], [nx, ny, pz], [ny, px, pz],
        [py, px, nz], [nx, py, nz], [ny, nx, nz], [px, ny, nz],
    ]);
}

function headerText(bytes) {
    const marker = "end_header\n";
    const latin = new TextDecoder("latin1").decode(bytes.subarray(0, Math.min(bytes.length, 4096)));
    const end = latin.indexOf(marker);
    assert(end >= 0, "PLY header has no end_header");
    return { text: latin.slice(0, end + marker.length), body: end + marker.length };
}

function addedFlags(bytes) {
    const header = headerText(bytes);
    assert(header.text.startsWith("ply\n"), "output is not PLY");
    assert(header.text.includes("format binary_little_endian 1.0"), header.text);
    assert(header.text.includes("property uchar added"), "output PLY has no added property");
    const vertices = Number(header.text.match(/element vertex (\d+)/)[1]);
    const faces = Number(header.text.match(/element face (\d+)/)[1]);
    let offset = header.body + vertices * 12;
    const flags = [];
    for (let face = 0; face < faces; face += 1) {
        assert(bytes[offset] === 3, `face ${face} is not a triangle`);
        offset += 13;
        flags.push(bytes[offset]);
        offset += 1;
    }
    assert(offset === bytes.length, `PLY size ${bytes.length} does not match ${offset}`);
    return flags;
}

const staging = mkdtempSync(path.join(tmpdir(), "meshready-wasm-"));
writeFileSync(path.join(staging, "package.json"), "{\"type\":\"module\"}\n");
copyFileSync(jsSource, path.join(staging, "meshready.js"));
copyFileSync(wasmSource, path.join(staging, "meshready.wasm"));

const imported = await import(pathToFileURL(path.join(staging, "meshready.js")).href);
assert(typeof imported.default === "function", "meshready.js did not default-export a factory");
const ready = await imported.default();

function repair(bytes, filename, maxBoundaryEdges, removeFloating = false, fixNonManifold = false, weldDuplicates = false, weldEpsilon = 0.0001) {
    const result = ready.repairMesh(bytes, filename, maxBoundaryEdges, removeFloating, fixNonManifold, weldDuplicates, weldEpsilon);
    assert(result && typeof result.ok === "boolean", "repairMesh returned no result");
    return result;
}

const before = new Uint8Array(readFileSync(path.join(root, "viewer/demo/before.ply")));
const filled = repair(before, "before.ply", 8);
assert(filled.ok, filled.error || "demo repair failed");
assert(filled.outputName === "before-repaired.ply", filled.outputName);
const report = JSON.parse(filled.reportJson);
assert(report.input === "before.ply", report.input);
assert(report.output === "before-repaired.ply", report.output);
assert(report.output_format === "ply_binary_little_endian", report.output_format);
assert(report.vertices === 42, `vertices ${report.vertices}`);
assert(report.faces === 60, `faces ${report.faces}`);
assert(report.boundary_loops === 1, `boundary_loops ${report.boundary_loops}`);
const fill = report.repairs.fill_small_holes;
assert(fill.status === "applied", JSON.stringify(fill));
assert(fill.max_boundary_edges === 8, `max ${fill.max_boundary_edges}`);
assert(fill.holes_filled === 2, `holes_filled ${fill.holes_filled}`);
assert(fill.faces_added === 3, `faces_added ${fill.faces_added}`);
assert(fill.largest_boundary_preserved === true, "largest boundary was not kept");
// Without the optional flags, component removal and non-manifold repair
// report "off" instead of the old "stub".
assert(report.repairs.remove_small_components === "off", "component removal is not off by default");
assert(report.repairs.fix_non_manifold === "off", "non-manifold repair is not off in WASM");
assert(report.repairs.weld_duplicate_points === "off", "weld is not off by default");
assert(report.diagnosis && report.diagnosis.duplicate_points, "diagnosis missing");
assert(report.diagnosis.duplicate_points.epsilon === 0.0001, "diagnosis epsilon");
// Before/after checklist: demo goes 57 -> 60 faces, 29 -> 22 boundary
// edges, stays an open surface (largest boundary preserved), so the
// closed-shell flag is false on both sides.
assert(report.checklist && report.checklist.before && report.checklist.after, "checklist missing");
assert(report.checklist.before.faces === 57, `checklist before faces ${report.checklist.before.faces}`);
assert(report.checklist.after.faces === 60, `checklist after faces ${report.checklist.after.faces}`);
assert(report.checklist.before.boundary_edges === 29, "checklist before boundary edges");
assert(report.checklist.after.boundary_edges === 22, "checklist after boundary edges");
assert(report.checklist.before.boundary_loops === 3, "checklist before loops");
assert(report.checklist.after.boundary_loops === 1, "checklist after loops");
assert(report.checklist.before.non_manifold_edges === 0, "checklist before non-manifold");
assert(report.checklist.after.duplicate_points.exact_duplicate_vertices === 0,
    "checklist after duplicates");
assert(report.checklist.before.closed_shell === false, "checklist before closed shell");
assert(report.checklist.after.closed_shell === false, "checklist after closed shell");
assert(report.closed_shell === false, "top-level closed shell");
assert(report.boundary_edges === 22, `top-level boundary edges ${report.boundary_edges}`);
assert(filled.nonManifoldSegments instanceof Float32Array, "demo pink segments type");
assert(filled.nonManifoldSegments.length === 0, "demo pink segments not empty");
assert(filled.nonManifoldEdgeCount === 0, "demo pink count");
assert(filled.beforeNonManifoldEdgeCount === 0, "demo before pink count");
assert(filled.problemEdgeSegmentCap === 200000, `segment cap ${filled.problemEdgeSegmentCap}`);
const flags = addedFlags(filled.ply);
assert(flags.length === 60, `flag count ${flags.length}`);
assert(flags.slice(0, 57).every((flag) => flag === 0), "input faces were marked added");
assert(flags.slice(57).every((flag) => flag === 1), "new faces were not marked added");

// Rim spike removal deletes faces before filling adds any. The flags must
// mark exactly the added faces, and the repair must not fail when more faces
// were removed than added.
for (const [name, expectRemoved, expectAdded] of [
    ["rim_spike.ply", 1, 6],
    ["three_rim_spikes.ply", 3, 1],
    ["open_island.ply", 0, 0],
]) {
    const input = new Uint8Array(readFileSync(path.join(root, "data/synthetic", name)));
    const spiked = repair(input, name, 10);
    assert(spiked.ok, `${name}: ${spiked.error}`);
    const spikedFill = JSON.parse(spiked.reportJson).repairs.fill_small_holes;
    const added = spikedFill.faces_added;
    assert(added === expectAdded, `${name} faces_added ${added}`);
    assert(spikedFill.rim_spike_faces_removed === expectRemoved,
        `${name} rim_spike_faces_removed ${spikedFill.rim_spike_faces_removed}`);
    const spikedFlags = addedFlags(spiked.ply);
    const firstAdded = spikedFlags.length - added;
    assert(spikedFlags.every((flag, face) => flag === (face >= firstAdded ? 1 : 0)),
        `${name} flags do not match the ${added} added faces`);
}

// A hole that cannot be triangulated, cut off from the outer edge by a thin
// curled strip, opens into the outer edge: the strip's 17 faces go, nothing
// is added, and the report says where the strip was.
{
    const name = "curled_edge_strip.ply";
    const input = new Uint8Array(readFileSync(path.join(root, "data/synthetic", name)));
    const opened = repair(input, name, 128);
    assert(opened.ok, `${name}: ${opened.error}`);
    const openedFill = JSON.parse(opened.reportJson).repairs.fill_small_holes;
    assert(openedFill.edge_strips_removed === 1, `${name} edge_strips_removed ${openedFill.edge_strips_removed}`);
    assert(openedFill.edge_strip_faces_removed === 17,
        `${name} edge_strip_faces_removed ${openedFill.edge_strip_faces_removed}`);
    assert(openedFill.holes_filled === 0 && openedFill.faces_added === 0, `${name} filled a hole`);
    assert(Array.isArray(openedFill.edge_strips) && openedFill.edge_strips.length === 1,
        `${name} edge_strips list`);
    const strip = openedFill.edge_strips[0];
    assert(strip.hole_edges === 18 && strip.faces === 17, `${name} strip ${JSON.stringify(strip)}`);
    assert(strip.min.length === 3 && strip.max.length === 3, `${name} strip bounds`);
    const openedFlags = addedFlags(opened.ply);
    assert(openedFlags.length === 464 - 17, `${name} face count ${openedFlags.length}`);
    assert(openedFlags.every((flag) => flag === 0), `${name} marked faces as added`);
}

// Each separate piece keeps its outer boundary. In the ring, the hole has
// more edges (32) than the outer rim (8) and is still the one that is filled.
for (const [name, expectFilled, expectAdded, expectKept] of [
    ["open_island.ply", 0, 0, 2],
    ["ring_coarse_rim.ply", 1, 30, 1],
]) {
    const input = new Uint8Array(readFileSync(path.join(root, "data/synthetic", name)));
    const pieces = repair(input, name, 128);
    assert(pieces.ok, `${name}: ${pieces.error}`);
    const piecesFill = JSON.parse(pieces.reportJson).repairs.fill_small_holes;
    assert(piecesFill.holes_filled === expectFilled, `${name} holes_filled ${piecesFill.holes_filled}`);
    assert(piecesFill.faces_added === expectAdded, `${name} faces_added ${piecesFill.faces_added}`);
    assert(piecesFill.outer_boundaries_kept === expectKept,
        `${name} outer_boundaries_kept ${piecesFill.outer_boundaries_kept}`);
}

const untouched = repair(before, "before.ply", 0);
assert(untouched.ok, untouched.error || "threshold 0 failed");
const untouchedReport = JSON.parse(untouched.reportJson);
assert(untouchedReport.repairs.fill_small_holes.holes_filled === 0, "threshold 0 filled a hole");
assert(untouchedReport.faces === 57, `threshold 0 faces ${untouchedReport.faces}`);
assert(untouchedReport.boundary_loops === 3, `threshold 0 loops ${untouchedReport.boundary_loops}`);

// The demo is a single component, so removing floating fragments first
// removes nothing and hole filling behaves exactly as without it.
const defloated = repair(before, "before.ply", 8, true);
assert(defloated.ok, defloated.error || "demo remove-floating repair failed");
const defloatedReport = JSON.parse(defloated.reportJson);
const defloatedRemoval = defloatedReport.repairs.remove_small_components;
assert(defloatedRemoval.status === "applied", JSON.stringify(defloatedRemoval));
assert(defloatedRemoval.components_removed === 0, `components_removed ${defloatedRemoval.components_removed}`);
assert(defloatedRemoval.faces_removed === 0, `faces_removed ${defloatedRemoval.faces_removed}`);
assert(defloatedReport.faces === 60, `remove-floating faces ${defloatedReport.faces}`);
assert(defloatedReport.repairs.fill_small_holes.holes_filled === 2, "remove-floating holes_filled");

// The demo is manifold, so fixing non-manifold edges first changes
// nothing: same 57 -> 60 hole filling, zero edges fixed.
const demoFixed = repair(before, "before.ply", 8, false, true);
assert(demoFixed.ok, demoFixed.error || "demo fix-non-manifold repair failed");
const demoFixedReport = JSON.parse(demoFixed.reportJson);
const demoFix = demoFixedReport.repairs.fix_non_manifold;
assert(demoFix.status === "applied", JSON.stringify(demoFix));
assert(demoFix.non_manifold_edges_fixed === 0, `demo non_manifold_edges_fixed ${demoFix.non_manifold_edges_fixed}`);
assert(demoFixedReport.faces === 60, `fix-non-manifold faces ${demoFixedReport.faces}`);
assert(demoFixedReport.non_manifold_edges === 0, `fix-non-manifold edges ${demoFixedReport.non_manifold_edges}`);
assert(demoFixedReport.repairs.fill_small_holes.holes_filled === 2, "fix-non-manifold holes_filled");
const demoFixedFlags = addedFlags(demoFixed.ply);
assert(demoFixedFlags.length === 60, `fix flag count ${demoFixedFlags.length}`);
assert(demoFixedFlags.slice(0, 57).every((flag) => flag === 0), "fix marked input faces added");
assert(demoFixedFlags.slice(57).every((flag) => flag === 1), "fix did not mark new faces added");

// Three faces sharing the edge 0-1: that edge is non-manifold. With the
// fix off it is reported as-is; with the fix on the vertices are split,
// the edge count drops to zero, and no face is added or removed
// (maxBoundaryEdges 0 keeps hole filling out of the way).
function nonManifoldPly() {
    const text = [
        "ply",
        "format ascii 1.0",
        "element vertex 5",
        "property float x",
        "property float y",
        "property float z",
        "element face 3",
        "property list uchar int vertex_indices",
        "end_header",
        "0 0 0",
        "1 0 0",
        "0 1 0",
        "0 -1 0",
        "0 0 1",
        "3 0 1 2",
        "3 1 0 3",
        "3 0 1 4",
        "",
    ].join("\n");
    return new TextEncoder().encode(text);
}
const fanKept = repair(nonManifoldPly(), "fan.ply", 0, false, false);
assert(fanKept.ok, fanKept.error || "non-manifold fan repair failed");
const fanKeptReport = JSON.parse(fanKept.reportJson);
assert(fanKeptReport.faces === 3, `fan kept faces ${fanKeptReport.faces}`);
assert(fanKeptReport.non_manifold_edges === 1, `fan kept non_manifold_edges ${fanKeptReport.non_manifold_edges}`);
assert(fanKeptReport.repairs.fix_non_manifold === "off", "fan fix is not off by default");
// Pink segments: one non-manifold edge 0-1, before and after (fix off).
assert(fanKept.nonManifoldSegments instanceof Float32Array, "fan pink segments type");
assert(fanKept.nonManifoldSegments.length === 6, `fan pink floats ${fanKept.nonManifoldSegments.length}`);
assert(fanKept.nonManifoldSegments[0] === 0 && fanKept.nonManifoldSegments[3] === 1,
    "fan pink endpoints");
assert(fanKept.nonManifoldEdgeCount === 1, "fan pink count");
assert(fanKept.nonManifoldSegmentsTruncated === false, "fan pink truncated");
assert(fanKept.beforeNonManifoldSegments.length === 6, "fan before pink floats");
assert(fanKeptReport.checklist.before.non_manifold_edges === 1, "fan checklist before pink");
assert(fanKeptReport.checklist.after.closed_shell === false, "fan closed shell");
const fanFixed = repair(nonManifoldPly(), "fan.ply", 0, false, true);
assert(fanFixed.ok, fanFixed.error || "non-manifold fan fix failed");
const fanFixedReport = JSON.parse(fanFixed.reportJson);
const fanFix = fanFixedReport.repairs.fix_non_manifold;
assert(fanFix.status === "applied", JSON.stringify(fanFix));
assert(fanFix.non_manifold_edges_fixed === 1, `fan non_manifold_edges_fixed ${fanFix.non_manifold_edges_fixed}`);
assert(fanFixedReport.non_manifold_edges === 0, `fan fixed non_manifold_edges ${fanFixedReport.non_manifold_edges}`);
assert(fanFixedReport.faces === 3, `fan fixed faces ${fanFixedReport.faces}`);
assert(fanFixed.nonManifoldSegments.length === 0, "fan fixed pink not empty");
assert(fanFixed.beforeNonManifoldSegments.length === 6, "fan fixed before pink floats");
assert(fanFixedReport.checklist.before.non_manifold_edges === 1, "fan fixed checklist before");
assert(fanFixedReport.checklist.after.non_manifold_edges === 0, "fan fixed checklist after");
const fanFlags = addedFlags(fanFixed.ply);
assert(fanFlags.length === 3 && fanFlags.every((flag) => flag === 0), "fan fix marked faces added");

// A floating fragment next to a two-triangle square: its boundary loop
// cannot be patched, so removal (keep largest) must drop it instead.
function floatingPly() {
    const text = [
        "ply",
        "format ascii 1.0",
        "element vertex 7",
        "property float x",
        "property float y",
        "property float z",
        "element face 3",
        "property list uchar int vertex_indices",
        "end_header",
        "0 0 0",
        "1 0 0",
        "1 1 0",
        "0 1 0",
        "10 10 10",
        "11 10 10",
        "10 11 10",
        "3 0 1 2",
        "3 0 2 3",
        "3 4 5 6",
        "",
    ].join("\n");
    return new TextEncoder().encode(text);
}
const floatingKept = repair(floatingPly(), "floating.ply", 0, false);
assert(floatingKept.ok, floatingKept.error || "floating kept repair failed");
const floatingKeptReport = JSON.parse(floatingKept.reportJson);
assert(floatingKeptReport.faces === 3, `floating kept faces ${floatingKeptReport.faces}`);
assert(floatingKeptReport.components === 2, `floating kept components ${floatingKeptReport.components}`);
const floatingRemoved = repair(floatingPly(), "floating.ply", 0, true);
assert(floatingRemoved.ok, floatingRemoved.error || "floating removed repair failed");
const floatingRemovedReport = JSON.parse(floatingRemoved.reportJson);
const floatingRemoval = floatingRemovedReport.repairs.remove_small_components;
assert(floatingRemoval.status === "applied", JSON.stringify(floatingRemoval));
assert(floatingRemoval.components_removed === 1, `floating components_removed ${floatingRemoval.components_removed}`);
assert(floatingRemoval.faces_removed === 1, `floating faces_removed ${floatingRemoval.faces_removed}`);
assert(floatingRemovedReport.faces === 2, `floating removed faces ${floatingRemovedReport.faces}`);
assert(floatingRemovedReport.components === 1, `floating removed components ${floatingRemovedReport.components}`);
const floatingFlags = addedFlags(floatingRemoved.ply);
assert(floatingFlags.length === 2 && floatingFlags.every((flag) => flag === 0), "floating removal marked faces added");


// Square split along a duplicated seam: vertices 4 and 5 duplicate 0 and
// 2 exactly. Diagnosis always reports them; welding is opt-in, so without
// the checkbox the seam (6 vertices, 2 components) survives, and with it
// the square welds to 4 vertices and 1 component.
function seamPly() {
    const text = [
        "ply",
        "format ascii 1.0",
        "element vertex 6",
        "property float x",
        "property float y",
        "property float z",
        "element face 2",
        "property list uchar int vertex_indices",
        "end_header",
        "0 0 0",
        "1 0 0",
        "1 1 0",
        "0 1 0",
        "0 0 0",
        "1 1 0",
        "3 0 1 2",
        "3 4 5 3",
        "",
    ].join("\n");
    return new TextEncoder().encode(text);
}
const seamKept = repair(seamPly(), "seam.ply", 0);
assert(seamKept.ok, seamKept.error || "seam kept repair failed");
const seamKeptReport = JSON.parse(seamKept.reportJson);
assert(seamKeptReport.vertices === 6, `seam kept vertices ${seamKeptReport.vertices}`);
assert(seamKeptReport.components === 2, `seam kept components ${seamKeptReport.components}`);
assert(seamKeptReport.diagnosis.duplicate_points.exact_duplicate_groups === 2, "seam exact groups");
assert(seamKeptReport.diagnosis.duplicate_points.exact_duplicate_vertices === 2, "seam exact vertices");
assert(seamKeptReport.repairs.weld_duplicate_points === "off", "seam weld is not off by default");
const seamWelded = repair(seamPly(), "seam.ply", 0, false, false, true);
assert(seamWelded.ok, seamWelded.error || "seam welded repair failed");
const seamWeldedReport = JSON.parse(seamWelded.reportJson);
const seamWeld = seamWeldedReport.repairs.weld_duplicate_points;
assert(seamWeld.status === "applied", JSON.stringify(seamWeld));
assert(seamWeld.vertices_merged === 2, `seam vertices_merged ${seamWeld.vertices_merged}`);
assert(seamWeld.faces_removed === 0, `seam weld faces_removed ${seamWeld.faces_removed}`);
assert(seamWeldedReport.vertices === 4, `seam welded vertices ${seamWeldedReport.vertices}`);
assert(seamWeldedReport.components === 1, `seam welded components ${seamWeldedReport.components}`);
assert(seamWeldedReport.faces === 2, `seam welded faces ${seamWeldedReport.faces}`);
const seamFlags = addedFlags(seamWelded.ply);
assert(seamFlags.length === 2 && seamFlags.every((flag) => flag === 0), "seam weld marked faces added");

// Two tetrahedra at the same place weld to one closed tetrahedron, and the
// non-manifold fix that follows has nothing to split.
const coincident = repair(
    new Uint8Array(readFileSync(path.join(root, "data/synthetic/coincident_tetrahedra.ply"))),
    "coincident.ply", 0, false, true, true);
assert(coincident.ok, coincident.error || "coincident tetrahedra repair failed");
const coincidentReport = JSON.parse(coincident.reportJson);
const coincidentWeld = coincidentReport.repairs.weld_duplicate_points;
assert(coincidentWeld.duplicate_faces_removed === 4, JSON.stringify(coincidentWeld));
assert(coincidentWeld.opposite_face_pairs_kept === 0, JSON.stringify(coincidentWeld));
assert(coincidentReport.faces === 4 && coincidentReport.components === 1 && coincidentReport.closed_shell,
    `coincident tetrahedra: ${coincidentReport.faces} faces, ${coincidentReport.components} components`);
assert(addedFlags(coincident.ply).every((flag) => flag === 0), "coincident weld marked faces added");

// A grid with 0.05 mm spacing stored in metres: the default epsilon is twice
// the spacing. Welding must refuse instead of collapsing the grid to a point,
// and work with an epsilon that fits.
function metresGridPly() {
    const side = 41;
    const vertices = [];
    const faces = [];
    for (let y = 0; y < side; y += 1) {
        for (let x = 0; x < side; x += 1) {
            vertices.push(`${x * 5e-5} ${y * 5e-5} 0`);
            if (x + 1 < side && y + 1 < side) {
                const a = y * side + x;
                faces.push(`3 ${a} ${a + 1} ${a + side + 1}`, `3 ${a} ${a + side + 1} ${a + side}`);
            }
        }
    }
    return new TextEncoder().encode(["ply", "format ascii 1.0", `element vertex ${vertices.length}`,
        "property double x", "property double y", "property double z", `element face ${faces.length}`,
        "property list uchar int vertex_indices", "end_header", ...vertices, ...faces, ""].join("\n"));
}
const metresRefused = repair(metresGridPly(), "metres.ply", 0, false, false, true);
assert(metresRefused.ok === false && /too large for this mesh/.test(metresRefused.error),
    `metres grid was not refused: ${metresRefused.error}`);
const metresKept = repair(metresGridPly(), "metres.ply", 0);
assert(metresKept.ok, metresKept.error);
assert(JSON.parse(metresKept.reportJson).diagnosis.duplicate_points.epsilon_check === "too_large",
    "metres grid epsilon check");
const metresWelded = repair(metresGridPly(), "metres.ply", 0, false, false, true, 1e-6);
assert(metresWelded.ok, metresWelded.error);
const metresReport = JSON.parse(metresWelded.reportJson);
assert(metresReport.vertices === 1681 && metresReport.faces === 3200,
    `metres grid ${metresReport.vertices} vertices, ${metresReport.faces} faces`);
assert(metresReport.diagnosis.duplicate_points.epsilon_check === "ok", "metres grid small epsilon check");
assert(metresReport.repairs.weld_duplicate_points.epsilon === 1e-6, "weld epsilon was not passed on");
assert(metresReport.checklist.after.duplicate_points.epsilon === 1e-6, "checklist epsilon");
assert(repair(before, "before.ply", 8, false, false, true, -1).ok === false, "negative epsilon was accepted");
assert(repair(before, "before.ply", 8, false, false, true, NaN).ok === false, "NaN epsilon was accepted");

const triangle = repair(triangleStl(), "triangle.stl", 32);
assert(triangle.ok, triangle.error || "triangle repair failed");
const triangleReport = JSON.parse(triangle.reportJson);
assert(triangleReport.input_format === "stl_binary", triangleReport.input_format);
assert(triangleReport.vertices === 3, `triangle vertices ${triangleReport.vertices}`);
assert(triangleReport.faces === 1, `triangle faces ${triangleReport.faces}`);
assert(triangleReport.boundary_loops === 1, `triangle loops ${triangleReport.boundary_loops}`);
assert(triangleReport.repairs.fill_small_holes.holes_filled === 0, "an open triangle was capped");
const octahedron = repair(openOctahedronStl(), "octahedron.stl", 32);
assert(octahedron.ok, octahedron.error || "octahedron repair failed");
const octahedronReport = JSON.parse(octahedron.reportJson);
assert(octahedronReport.closed_shell === true, "octahedron was not closed");
assert(octahedronReport.repairs.fill_small_holes.holes_filled === 1, "octahedron hole was not filled");
const octahedronFlags = addedFlags(octahedron.ply);
assert(octahedronFlags.length === 8 && octahedronFlags.every((flag, face) => flag === (face === 7 ? 1 : 0)),
    "octahedron added flags");

// Truncated inputs must be rejected, not repaired as a smaller mesh.
const truncatedPly = repair(before.subarray(0, before.length - 10), "before.ply", 8);
assert(truncatedPly.ok === false && truncatedPly.error, "truncated PLY was accepted");
const truncatedStl = repair(triangleStl().subarray(0, 100), "triangle.stl", 32);
assert(truncatedStl.ok === false && truncatedStl.error, "truncated STL was accepted");

const garbage = repair(new Uint8Array([1, 2, 3, 4]), "bad.stl", 32);
assert(garbage.ok === false && typeof garbage.error === "string" && garbage.error.length > 0, "bad STL was accepted");
const wrongType = repair(new Uint8Array([1, 2, 3, 4]), "mesh.obj", 32);
assert(wrongType.ok === false, "a .obj name was accepted");

// The 100 MB input limit is checked before the bytes are copied into
// WebAssembly memory, so an oversized file must fail fast, not after a
// large allocation.
const oversized = repair(new Uint8Array(100 * 1024 * 1024 + 1), "big.stl", 32);
assert(oversized.ok === false && /too large/.test(oversized.error || ""), "oversized input was not rejected");

console.log("wasm smoke ok");
console.log(`demo holes_filled=${fill.holes_filled} faces_added=${fill.faces_added} ply_bytes=${filled.ply.length}`);
