// Static checks for the viewer wiring that needs no browser: the shared
// 100 MB limit, the parse worker round-trip on the synthetic demo, the
// vendored three.js files, and the relative three.js imports + CSP.
// Usage: node scripts/viewer_smoke.mjs

import { readFileSync, existsSync } from "node:fs";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { Worker } from "node:worker_threads";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "..");
const viewer = path.join(root, "viewer");

function assert(condition, message) {
    if (!condition) {
        throw new Error(message);
    }
}

const { MAX_MESH_BYTES, MAX_PROBLEM_EDGE_SEGMENTS, parseMesh, boundaryEdges, problemEdges, diagnoseMesh, addedPatches, isDegenerateAt, holeDiagnosisText } = await import(pathToFileURL(path.join(viewer, "js/parse.js")).href);
assert(MAX_MESH_BYTES === 100 * 1024 * 1024, `MAX_MESH_BYTES is ${MAX_MESH_BYTES}`);

const indexHtml = readFileSync(path.join(viewer, "index.html"), "utf-8");
assert(!indexHtml.includes("cdn.jsdelivr.net"), "index.html still loads three.js from a CDN");
assert(!indexHtml.includes("https://cdn"), "index.html still references a CDN");
assert(!indexHtml.includes("importmap"), "index.html has an import map; imports are relative");
assert(indexHtml.includes('http-equiv="Content-Security-Policy"'), "index.html has no CSP");
assert(indexHtml.includes("default-src 'self'"), "CSP does not restrict to self");
assert(indexHtml.includes('id="cancel-repair"'), "index.html has no cancel button");
assert(indexHtml.includes('id="fix-non-manifold"'), "index.html has no fix-non-manifold checkbox");
assert(indexHtml.includes('id="weld-duplicates"'), "index.html has no weld-duplicates checkbox");
assert(/id="weld-epsilon"[^>]*value="0\.0001"/.test(indexHtml), "index.html has no weld-epsilon field with the default value");
assert(indexHtml.includes("Boundary"), "index.html legend has no boundary entry");
assert(indexHtml.includes("Non-manifold"), "index.html legend has no non-manifold entry");
assert(indexHtml.includes("legend-icon icon-boundary"), "index.html legend has no red boundary icon");
assert(indexHtml.includes("legend-icon icon-non-manifold"), "index.html legend has no pink non-manifold icon");
assert(indexHtml.includes("legend-icon icon-added"), "index.html legend has no amber added icon");
assert(indexHtml.includes("verdict-badge"), "index.html has no verdict badge");
assert(indexHtml.includes("Repair module loads on first Repair."), "index.html does not note lazy repair loading");
// UX redesign pipeline: drop zone, four numbered steps, verdict,
// collapsed advanced options, compare slider, big downloads, collapsed
// download help. No flat toolbar of checkboxes.
for (const marker of ['id="drop-zone"', "Drop an STL or PLY file here", 'id="load-demo"',
        'id="verdict"', 'id="diagnosis-body"', 'id="compare-slider"',
        "Advanced options", "Download not working?", 'class="download-big"',
        'id="step-load"', 'id="step-diagnosis"', 'id="step-repair"', 'id="step-result"']) {
    assert(indexHtml.includes(marker), `index.html missing redesign marker ${marker}`);
}
assert(!indexHtml.includes('class="toolbar"'), "index.html still has the flat checkbox toolbar");
assert(indexHtml.indexOf('id="repair"') < indexHtml.indexOf("Advanced options"),
    "Repair button is not before the collapsed advanced options");

const mainJs = readFileSync(path.join(viewer, "js/main.js"), "utf-8");
assert(mainJs.includes("parse-worker.js"), "main.js does not use the parse worker");
assert(mainJs.includes("terminateRepairWorker"), "main.js has no repair cancel path");
assert(mainJs.includes("MAX_MESH_BYTES"), "main.js does not check the size limit");
assert(!mainJs.includes("parseMesh(buffer"), "main.js still parses on the main thread");
assert(!mainJs.includes("boundaryEdges(parsed"), "main.js still computes boundary edges on the main thread");
assert(mainJs.includes("fixNonManifold"), "main.js does not pass fixNonManifold");
assert(mainJs.includes("weldDuplicates"), "main.js does not pass weldDuplicates");
assert(/^\s+weldEpsilon,$/m.test(mainJs), "main.js does not pass weldEpsilon");
assert(mainJs.includes("epsilon_check"), "main.js does not show the epsilon check");
assert(!mainJs.includes("probeRepair"), "main.js still probes/loads repair on page load");
assert(mainJs.includes("requestRender"), "main.js has no render-on-demand dirty flag");
assert(mainJs.includes("renderChecklist"), "main.js has no before/after result cards");
assert(mainJs.includes("open intraoral scan"), "main.js closed-shell tooltip missing");
// Icon-first report: SVG icon cards, traffic-light verdict, tooltips
// carry the explanation, no text checklist table, no emoji icons.
for (const marker of ["ICON_PATHS", "checkCard", "verdictBadge", "beforeAfter",
        "check-grid", "Repairable", "Partly repaired", "Duplicates exact",
        "report-details"]) {
    assert(mainJs.includes(marker), `main.js missing icon-report marker ${marker}`);
}
assert(!mainJs.includes('table.className = "checklist"'), "main.js still builds the text checklist table");
assert(!mainJs.includes("Press Repair in step 3; the largest"), "main.js verdict is still a paragraph");
assert(!/[\u{1F300}-\u{1FAFF}]/u.test(mainJs), "main.js uses emoji icons");
assert(mainJs.includes("copyTextLayered"), "main.js has no layered copy fallback");
assert(mainJs.includes("execCommand"), "main.js has no legacy copy fallback");
assert(mainJs.includes("manual-copy"), "main.js has no manual-copy panel wiring");
assert(mainJs.includes("openInNewTab"), "main.js has no open-in-new-tab download fallback");
assert(mainJs.includes("afterMeshAsAsciiPly"), "main.js has no copy-PLY-as-text path");
assert(mainJs.includes("renderDiagnosis"), "main.js has no step-2 diagnosis cards");
assert(mainJs.includes("applyCompare"), "main.js has no before/after wipe slider");
assert(mainJs.includes("clipPath"), "main.js compare does not clip the After pane");
assert(mainJs.includes("clearResult"), "main.js does not clear stale results on new load");
assert(indexHtml.includes('id="manual-copy-text"'), "index.html has no manual-copy textarea");
assert(indexHtml.includes('id="copy-ply"'), "index.html has no copy-PLY button");
assert(indexHtml.includes("blob:"), "CSP does not allow blob: for downloads");
const stylesCss = readFileSync(path.join(viewer, "styles.css"), "utf-8");
assert(stylesCss.includes("prefers-color-scheme: dark"), "styles.css does not follow system colour scheme");
for (const marker of [".check-grid", ".check-card", ".verdict-badge", ".verdict-dot",
        ".status-ok", ".status-warn", ".status-bad", ".before-after"]) {
    assert(stylesCss.includes(marker), `styles.css missing icon-card style ${marker}`);
}
assert(!stylesCss.includes("#ff4d6d") && !stylesCss.includes("#ff4dff"), "styles.css still has glaring problem colours");
const viewJs = readFileSync(path.join(viewer, "js/view.js"), "utf-8");
assert(viewJs.includes("prefers-color-scheme: dark"), "view.js does not follow system colour scheme");
assert(!viewJs.includes("0xff4d6d") && !viewJs.includes("0xff4dff"), "view.js still has glaring problem colours");

const repairWorkerJs = readFileSync(path.join(viewer, "js/repair-worker.js"), "utf-8");
assert(repairWorkerJs.includes("MAX_MESH_BYTES"), "repair worker does not check the size limit");
assert(repairWorkerJs.includes("Boolean(message.fixNonManifold)"), "repair worker does not pass fixNonManifold");
assert(repairWorkerJs.includes("message.weldEpsilon"), "repair worker does not pass weldEpsilon");

for (const vendored of ["vendor/three.module.js", "vendor/controls/OrbitControls.js"]) {
    const file = path.join(viewer, vendored);
    assert(existsSync(file), `${vendored} is missing`);
    assert(readFileSync(file).length > 1000, `${vendored} looks empty`);
}
const orbitControls = readFileSync(path.join(viewer, "vendor/controls/OrbitControls.js"), "utf-8");
assert(orbitControls.includes("from '../three.module.js'"), "vendored OrbitControls does not import ../three.module.js");
// Without an import map, a bare "three" specifier would stop the page.
for (const file of ["js/main.js", "js/view.js", "vendor/controls/OrbitControls.js"]) {
    const source = readFileSync(path.join(viewer, file), "utf-8");
    const specifiers = [...source.matchAll(/^(?:import\b[^;]*?|\} )from\s+["']([^"']+)["'];/gm)].map((match) => match[1]);
    assert(specifiers.length > 0, `${file}: no imports found`);
    for (const specifier of specifiers) {
        assert(specifier.startsWith("."), `${file} imports bare specifier ${specifier}`);
        readFileSync(path.resolve(path.dirname(path.join(viewer, file)), specifier));
    }
}

// Parse the synthetic demo through the real parse worker, as the page
// does, and check the boundary count matches the known demo shape.
const before = readFileSync(path.join(viewer, "demo/before.ply"));
const worker = new Worker(path.join(viewer, "js/parse-worker.js"), { type: "module" });
const mesh = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error("parse worker timed out")), 30000);
    worker.on("message", (data) => {
        clearTimeout(timer);
        if (data.ok) {
            resolve(data.mesh);
        } else {
            reject(new Error(data.error || "parse worker failed"));
        }
    });
    worker.on("error", (error) => {
        clearTimeout(timer);
        reject(error);
    });
    worker.postMessage({ type: "parse", id: 1, bytes: before, filename: "before.ply" });
});
await worker.terminate();
assert(mesh.positions.length / 3 === 42, `demo vertices ${mesh.positions.length / 3}`);
assert(mesh.indices.length / 3 === 57, `demo faces ${mesh.indices.length / 3}`);
assert(mesh.boundaryCount === 29, `demo boundary edges ${mesh.boundaryCount}`);
assert(mesh.nonManifoldCount === 0, `demo non-manifold edges ${mesh.nonManifoldCount}`);
assert(mesh.formatLabel === "PLY ASCII", `demo format ${mesh.formatLabel}`);
// Load-time diagnosis (step 2) matches the C++ checklist "before" side
// of demo/report.json: 3 boundary loops, 1 component, no duplicates.
assert(mesh.diagnosis, "parse worker returned no diagnosis");
assert(mesh.diagnosis.boundaryLoops === 3, `demo boundary loops ${mesh.diagnosis.boundaryLoops}`);
assert(mesh.diagnosis.boundaryEdges === 29, `demo diagnosis boundary edges ${mesh.diagnosis.boundaryEdges}`);
assert(mesh.diagnosis.components === 1, `demo components ${mesh.diagnosis.components}`);
assert(mesh.diagnosis.floatingFragments === 0, `demo floating ${mesh.diagnosis.floatingFragments}`);
assert(mesh.diagnosis.duplicateVertices === 0, `demo duplicates ${mesh.diagnosis.duplicateVertices}`);
assert(mesh.diagnosis.nonManifoldEdges === 0, `demo diagnosis non-manifold ${mesh.diagnosis.nonManifoldEdges}`);
assert(mesh.diagnosis.closedShell === false, "demo closed shell");

// Duplicate x/y/z vertex properties and trailing extra data are rejected
// instead of silently overwriting / being ignored.
function expectParseError(bytes, filename, pattern, label) {
    try {
        parseMesh(bytes, filename);
    } catch (error) {
        assert(pattern.test(error.message), `${label}: ${error.message}`);
        return;
    }
    throw new Error(`${label} was accepted`);
}
const duplicateXPly = new TextEncoder().encode([
    "ply", "format ascii 1.0", "element vertex 1",
    "property float x", "property float x", "property float y", "property float z",
    "element face 0", "property list uchar int vertex_indices", "end_header",
    "0 9 0 0", "",
].join("\n"));
expectParseError(duplicateXPly, "dup.ply", /duplicate vertex property 'x'/, "duplicate x PLY");
const trailingPly = new TextEncoder().encode(`${new TextDecoder().decode(before)}999\n`);
expectParseError(trailingPly, "before.ply", /extra data/, "trailing-token PLY");

// Boundary edges use a numeric key; a 3-face fan sharing one edge has
// exactly the 6 outer edges on the boundary.
const fanBoundary = boundaryEdges(
    new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 1]),
    new Uint32Array([0, 1, 2, 1, 0, 3, 0, 1, 4]),
);
assert(fanBoundary.count === 6, `fan boundary edges ${fanBoundary.count}`);

// Problem edges: the 3-face fan's shared edge is non-manifold (pink),
// its 6 outer edges are boundary (red); a same-direction pair counts as
// non-manifold too, matching the C++ definition.
assert(MAX_PROBLEM_EDGE_SEGMENTS === 200000, `segment cap ${MAX_PROBLEM_EDGE_SEGMENTS}`);
const fanProblem = problemEdges(
    new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 1]),
    new Uint32Array([0, 1, 2, 1, 0, 3, 0, 1, 4]),
);
assert(fanProblem.boundaryCount === 6, `fan problem boundary ${fanProblem.boundaryCount}`);
assert(fanProblem.nonManifoldCount === 1, `fan non-manifold ${fanProblem.nonManifoldCount}`);
assert(fanProblem.nonManifold.length === 6, "fan pink segment is not one segment");
assert(fanProblem.nonManifold[0] === 0 && fanProblem.nonManifold[3] === 1,
    "fan pink segment endpoints");
assert(!fanProblem.boundaryTruncated && !fanProblem.nonManifoldTruncated, "fan truncated");
const sameDirection = problemEdges(
    new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1]),
    new Uint32Array([0, 1, 2, 0, 1, 3]),
);
assert(sameDirection.nonManifoldCount === 1, `same-direction non-manifold ${sameDirection.nonManifoldCount}`);
assert(sameDirection.boundaryCount === 4, `same-direction boundary ${sameDirection.boundaryCount}`);

// diagnoseMesh on synthetic shapes: a closed tetrahedron is a closed
// shell with no loops; two separate triangles are two components with
// one floating fragment; a duplicated vertex position is counted.
const tetra = diagnoseMesh(
    new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1]),
    new Uint32Array([0, 2, 1, 0, 1, 3, 1, 2, 3, 2, 0, 3]),
    problemEdges(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1]),
        new Uint32Array([0, 2, 1, 0, 1, 3, 1, 2, 3, 2, 0, 3])),
);
assert(tetra.closedShell === true && tetra.boundaryLoops === 0 && tetra.components === 1,
    `tetra diagnosis ${JSON.stringify(tetra)}`);
const twoTris = diagnoseMesh(
    new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 5, 5, 0, 6, 5, 0, 5, 6, 0, 0, 0, 0]),
    new Uint32Array([0, 1, 2, 3, 4, 5]),
    null,
);
assert(twoTris.components === 2 && twoTris.floatingFragments === 1,
    `two-triangle components ${JSON.stringify(twoTris)}`);
assert(twoTris.boundaryLoops === 2, `two-triangle loops ${twoTris.boundaryLoops}`);
assert(twoTris.duplicateVertices === 1 && twoTris.duplicateGroups === 1,
    `duplicate diagnosis ${JSON.stringify(twoTris)}`);

// Real-scan display fixes (all synthetic meshes here; no scan data).
// grid(n, skip) is an n x n grid of unit cells in z = 0, two triangles a
// cell, leaving out the cells listed in skip (a hole inside the grid).
function grid(n, skip = [], offset = [0, 0, 0]) {
    const positions = [];
    for (let y = 0; y <= n; y += 1) {
        for (let x = 0; x <= n; x += 1) {
            positions.push(x + offset[0], y + offset[1], offset[2]);
        }
    }
    const indices = [];
    const at = (x, y) => y * (n + 1) + x;
    for (let y = 0; y < n; y += 1) {
        for (let x = 0; x < n; x += 1) {
            if (skip.some(([sx, sy]) => sx === x && sy === y)) {
                continue;
            }
            indices.push(at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y), at(x + 1, y + 1), at(x, y + 1));
        }
    }
    return { positions, indices };
}
function joinMeshes(...meshes) {
    const positions = [];
    const indices = [];
    for (const mesh of meshes) {
        const base = positions.length / 3;
        positions.push(...mesh.positions);
        indices.push(...mesh.indices.map((index) => index + base));
    }
    return { positions: new Float32Array(positions), indices: new Uint32Array(indices) };
}
function diagnose(mesh) {
    return diagnoseMesh(mesh.positions, mesh.indices, problemEdges(mesh.positions, mesh.indices));
}

// 1. Degenerate faces (a vertex index used twice) are dropped by the C++
// loader. The viewer must not count their doubled edge as non-manifold,
// and reports them on their own.
{
    const base = grid(3);
    // Two degenerate faces on an interior edge (4-5) and one on the outer
    // edge (0-1): before the fix these made 2 edges non-manifold.
    const mesh = joinMeshes({ positions: base.positions, indices: [...base.indices, 4, 4, 5, 5, 4, 4, 0, 1, 1] });
    assert(isDegenerateAt(mesh.indices, mesh.indices.length - 3), "isDegenerateAt misses a repeated index");
    const problem = problemEdges(mesh.positions, mesh.indices);
    assert(problem.nonManifoldCount === 0, `degenerate faces counted as non-manifold: ${problem.nonManifoldCount}`);
    assert(problem.boundaryCount === 12, `degenerate faces changed the boundary: ${problem.boundaryCount}`);
    const d = diagnoseMesh(mesh.positions, mesh.indices, problem);
    assert(d.faces === 21 && d.validFaces === 18 && d.degenerateFaces === 3,
        `degenerate face counts ${d.faces}/${d.validFaces}/${d.degenerateFaces}`);
    assert(d.components === 1 && d.floatingFragments === 0 && d.holes === 0 && d.nonManifoldEdges === 0,
        `degenerate diagnosis ${JSON.stringify({ c: d.components, h: d.holes, nm: d.nonManifoldEdges })}`);
    // A degenerate face whose vertices nothing else uses is no component.
    const lone = joinMeshes(base, { positions: [9, 9, 0, 10, 9, 0], indices: [0, 0, 1] });
    const dl = diagnose(lone);
    assert(dl.components === 1 && dl.floatingFragments === 0 && dl.degenerateFaces === 1,
        `lone degenerate face became a component: ${dl.components}`);
}

// 2. A floating fragment's open rim is its outer boundary, not a hole:
// counted under Floating only, listed with size and position, and marked
// per face for the teal overlay.
{
    const main = grid(4, [[1, 1]]);  // one inner hole
    const speck = { positions: [20, 20, 1, 20.2, 20, 1, 20, 20.1, 1], indices: [0, 1, 2] };
    const strip = grid(1, [], [30, 0, 2]);  // 2 faces, 4 rim edges
    const mesh = joinMeshes(main, speck, strip);
    const d = diagnose(mesh);
    assert(d.boundaryLoops === 4, `loops ${d.boundaryLoops}`);
    assert(d.outerBoundaries === 3, `outer boundaries ${d.outerBoundaries}`);
    assert(d.holes === 1, `fragment rims counted as holes: holes ${d.holes}`);
    assert(d.floatingFragments === 2 && d.fragments.length === 2 && !d.fragmentsTruncated,
        `fragments ${d.floatingFragments}/${d.fragments.length}`);
    const [first, second] = d.fragments;
    assert(first.faces === 2 && first.boundaryEdges === 4, `strip fragment ${JSON.stringify(first)}`);
    assert(second.faces === 1 && second.boundaryEdges === 3, `speck fragment ${JSON.stringify(second)}`);
    assert(Math.abs(second.size[0] - 0.2) < 1e-5 && Math.abs(second.size[1] - 0.1) < 1e-5 && second.size[2] === 0,
        `speck size ${second.size}`);
    assert(Math.abs(second.center[0] - 20.1) < 1e-5 && second.center[2] === 1, `speck centre ${second.center}`);
    const mainFaces = main.indices.length / 3;
    const marked = [...d.fragmentMask].map((value, face) => value ? face : -1).filter((face) => face >= 0);
    assert(marked.length === 3 && marked[0] === mainFaces, `fragment mask ${marked}`);
    // No fragments: nothing listed, nothing marked.
    const clean = diagnose(joinMeshes(main));
    assert(clean.fragments.length === 0 && clean.fragmentMask.every((value) => value === 0) && clean.holes === 1,
        "clean mesh lists fragments");
    // The one open hole is listed with its edges and box; fragment rims are not.
    assert(d.openHoles.length === 1 && !d.openHolesTruncated, `open holes ${d.openHoles.length}`);
    const [hole] = d.openHoles;
    assert(hole.edges === 4, `open hole edges ${hole.edges}`);
    assert(hole.min[0] === 1 && hole.min[1] === 1 && hole.max[0] === 2 && hole.max[1] === 2,
        `open hole box ${hole.min} ${hole.max}`);
    assert(hole.center[0] === 1.5 && hole.center[1] === 1.5 && hole.size[2] === 0, `open hole centre ${hole.center}`);
}

// 2b. Open holes: every loop but each piece's outer boundary, most edges
// first, with the bounding box of its corners.
{
    // A 1-cell hole (4 edges) and a 2x1-cell hole (6 edges) in an 8x8 grid.
    const d = diagnose(grid(8, [[1, 1], [4, 4], [5, 4]]));
    assert(d.holes === 2 && d.openHoles.length === 2, `open holes ${d.holes}/${d.openHoles.length}`);
    assert(d.openHoles[0].edges === 6 && d.openHoles[1].edges === 4,
        `open hole order ${d.openHoles.map((hole) => hole.edges)}`);
    assert(d.openHoles[0].center[0] === 5 && d.openHoles[0].center[1] === 4.5,
        `wide hole centre ${d.openHoles[0].center}`);
    assert(diagnose(grid(3)).openHoles.length === 0, "a plain grid lists open holes");
}

// 3. Filled patches: added faces grouped per filled hole, largest first.
{
    const mesh = joinMeshes(grid(4));
    const added = new Uint8Array(mesh.indices.length / 3);
    // Cell (0,0) and cell (1,0) touch -> one patch of 4 faces; cell (3,3)
    // alone -> one patch of 2 faces.
    for (const face of [0, 1, 2, 3, 30, 31]) {
        added[face] = 1;
    }
    const info = addedPatches(mesh.positions, mesh.indices, added);
    assert(info.count === 2 && !info.truncated, `patch count ${info.count}`);
    assert(info.patches[0].faces === 4 && info.patches[1].faces === 2,
        `patch sizes ${info.patches.map((patch) => patch.faces)}`);
    assert(info.patches[1].center[0] === 3.5 && info.patches[1].center[1] === 3.5, `patch centre ${info.patches[1].center}`);
    assert(addedPatches(mesh.positions, mesh.indices, null).count === 0, "patches without added flags");
    assert(info.patches[0].rimBend === 0 && info.patches[0].innerBend === 0,
        `flat patch bends ${info.patches[0].rimBend} ${info.patches[0].innerBend}`);
}

// Bends of a patch: a square folded up at right angles along x = 1. The two
// added faces are the wall, with one inner edge between them.
{
    const positions = new Float32Array([
        0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0,  // flat part, z = 0
        1, 0, 1, 1, 1, 1,                    // wall above x = 1
    ]);
    const indices = new Uint32Array([
        0, 1, 2, 0, 2, 3,  // old faces
        1, 4, 5, 1, 5, 2,  // added: the wall, 90 degrees to the old faces
    ]);
    const added = new Uint8Array([0, 0, 1, 1]);
    const info = addedPatches(positions, indices, added);
    assert(info.count === 1, `folded patch count ${info.count}`);
    assert(Math.abs(info.patches[0].rimBend - 90) < 1e-6, `rim bend ${info.patches[0].rimBend}`);
    assert(Math.abs(info.patches[0].innerBend) < 1e-6, `inner bend ${info.patches[0].innerBend}`);

    // A sliver folded back over the wall (height 1/1000 of its edge) is
    // left out: the 90 degree bend to the flat part is still the sharpest.
    const withSliver = new Float32Array([...positions, 1, 0.001, 0.5]);
    const sliverIndices = new Uint32Array([...indices, 4, 1, 6]);
    const sliverAdded = new Uint8Array([0, 0, 1, 1, 0]);
    const sliver = addedPatches(withSliver, sliverIndices, sliverAdded);
    assert(Math.abs(sliver.patches[0].rimBend - 90) < 1e-6, `rim bend beside a sliver ${sliver.patches[0].rimBend}`);
}

// Hole diagnosis text: one line per hole, most faces first, numbers only.
{
    const text = holeDiagnosisText({ hole_diagnosis: [
        { edges: 4, center: [1, 2, 3], result: "lid", faces_added: 2, vertices_added: 0, lid_bend: 26.6,
            smooth_bend: -1, smooth_note: "no new vertices", membrane_bend: -1, membrane_note: "",
            rim_slivers: 0, fold_edges: 0, max_fold: 0, pieces: [33], flaps_found: 0, opened_bend: -1,
            flap_note: "none found" },
        { edges: 30, center: [-1.234, 0, 5], result: "smooth", faces_added: 60, vertices_added: 16, lid_bend: 41,
            smooth_bend: 18.4, smooth_note: "used", membrane_bend: -1, membrane_note: "",
            rim_slivers: 2, fold_edges: 3, max_fold: 120.5, pieces: [2, 40], flaps_found: 0, opened_bend: -1,
            flap_note: "none found", fold_faces: 22, folded_bend: 4.2, fold_note: "not 10 degrees better" },
    ] });
    const lines = text.split("\n");
    assert(lines.length === 3 && lines[0] === "MeshReady hole diagnosis v2, 2 holes", `diagnosis header ${lines[0]}`);
    assert(lines[1].startsWith("#1 | edges 30 | at -1.23,0.00,5.00 | result smooth | faces 60"), `diagnosis line ${lines[1]}`);
    assert(lines[1].includes("smooth 18 (used)") && lines[1].includes("pieces 2,40") && lines[1].includes("max_fold 121"),
        `diagnosis values ${lines[1]}`);
    assert(lines[1].endsWith("trimmed 4 (not 10 degrees better, 22 faces)"), `diagnosis trim ${lines[1]}`);
    assert(lines[2].endsWith("trimmed - (-, - faces)"), `diagnosis trim blanks ${lines[2]}`);
    assert(lines[2].includes("smooth - (no new vertices)") && lines[2].includes("membrane - (-)"), `diagnosis blanks ${lines[2]}`);
    assert(holeDiagnosisText(null) === "MeshReady hole diagnosis v2, 0 holes", "diagnosis without a report");
}

// 4. The same through the real parse worker, from a PLY with a degenerate
// face and a floating triangle, as the page loads it.
{
    const ply = [
        "ply", "format ascii 1.0", "element vertex 7",
        "property float x", "property float y", "property float z",
        "element face 4", "property list uchar int vertex_indices", "end_header",
        "0 0 0", "1 0 0", "1 1 0", "0 1 0", "5 5 0", "5.1 5 0", "5 5.1 0",
        "3 0 1 2", "3 0 2 3", "3 0 0 1", "3 4 5 6", "",
    ].join("\n");
    const parseWorker = new Worker(path.join(viewer, "js/parse-worker.js"), { type: "module" });
    const parsed = await new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("parse worker timed out")), 30000);
        parseWorker.on("message", (data) => {
            clearTimeout(timer);
            data.ok ? resolve(data.mesh) : reject(new Error(data.error));
        });
        parseWorker.on("error", reject);
        parseWorker.postMessage({ type: "parse", id: 2, bytes: new TextEncoder().encode(ply), filename: "synthetic.ply" });
    });
    await parseWorker.terminate();
    const d = parsed.diagnosis;
    assert(parsed.nonManifoldCount === 0, `worker non-manifold ${parsed.nonManifoldCount}`);
    assert(d.degenerateFaces === 1 && d.faces === 4 && d.holes === 0 && d.floatingFragments === 1,
        `worker diagnosis ${JSON.stringify({ deg: d.degenerateFaces, f: d.faces, h: d.holes, fl: d.floatingFragments })}`);
    assert(d.fragmentMask instanceof Uint8Array && d.fragmentMask[3] === 1 && d.fragmentMask[0] === 0,
        "worker fragment mask");
    assert(parsed.patches && parsed.patches.count === 0, "worker patches without added property");
}

// Page wiring for the above.
for (const marker of ['id="floating"', 'id="patch-body"', "legend-icon icon-floating"]) {
    assert(indexHtml.includes(marker), `index.html missing ${marker}`);
}
for (const marker of ["Degenerate removed", "Floating pieces", "Filled patches", "Holes left open",
        "Edge strips removed", "edgeStripList", "edge_strip_faces_removed", "renderOpenHoles", "focusPiece",
        "setMarker", "fragmentMask", "renderPatches", "left: ${leftText}"]) {
    assert(mainJs.includes(marker), `main.js missing ${marker}`);
}
for (const marker of ["splitFaces", "floatingMaterial", "Box3Helper", "showFloating"]) {
    assert(viewJs.includes(marker), `view.js missing ${marker}`);
}

console.log("viewer smoke ok");
console.log(`demo vertices=42 faces=57 boundary_edges=${mesh.boundaryCount} limit_bytes=${MAX_MESH_BYTES}`);
