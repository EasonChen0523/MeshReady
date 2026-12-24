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

const { MAX_MESH_BYTES, MAX_PROBLEM_EDGE_SEGMENTS, parseMesh, boundaryEdges, problemEdges, diagnoseMesh } = await import(pathToFileURL(path.join(viewer, "js/parse.js")).href);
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

console.log("viewer smoke ok");
console.log(`demo vertices=42 faces=57 boundary_edges=${mesh.boundaryCount} limit_bytes=${MAX_MESH_BYTES}`);
