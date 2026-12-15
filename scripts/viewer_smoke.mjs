// Static checks for the viewer wiring that needs no browser: the shared
// 100 MB limit, the parse worker round-trip on the synthetic demo, the
// vendored three.js files, and the same-origin import map + CSP.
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

const { MAX_MESH_BYTES, MAX_PROBLEM_EDGE_SEGMENTS, parseMesh, boundaryEdges, problemEdges } = await import(pathToFileURL(path.join(viewer, "js/parse.js")).href);
assert(MAX_MESH_BYTES === 100 * 1024 * 1024, `MAX_MESH_BYTES is ${MAX_MESH_BYTES}`);

const indexHtml = readFileSync(path.join(viewer, "index.html"), "utf-8");
assert(!indexHtml.includes("cdn.jsdelivr.net"), "index.html still loads three.js from a CDN");
assert(!indexHtml.includes("https://cdn"), "index.html still references a CDN");
assert(indexHtml.includes('"three": "./vendor/three.module.js"'), "import map does not point at vendored three.js");
assert(indexHtml.includes('"three/addons/": "./vendor/"'), "import map does not point at vendored addons");
assert(indexHtml.includes('http-equiv="Content-Security-Policy"'), "index.html has no CSP");
assert(indexHtml.includes("default-src 'self'"), "CSP does not restrict to self");
assert(indexHtml.includes('id="cancel-repair"'), "index.html has no cancel button");
assert(indexHtml.includes('id="fix-non-manifold"'), "index.html has no fix-non-manifold checkbox");
assert(indexHtml.includes('id="weld-duplicates"'), "index.html has no weld-duplicates checkbox");
assert(indexHtml.includes("Boundary / open"), "index.html legend has no boundary entry");
assert(indexHtml.includes("Non-manifold"), "index.html legend has no non-manifold entry");
assert(indexHtml.includes("swatch non-manifold"), "index.html legend has no pink swatch");
assert(indexHtml.includes("Repair module loads on first Repair."), "index.html does not note lazy repair loading");

const mainJs = readFileSync(path.join(viewer, "js/main.js"), "utf-8");
assert(mainJs.includes("parse-worker.js"), "main.js does not use the parse worker");
assert(mainJs.includes("terminateRepairWorker"), "main.js has no repair cancel path");
assert(mainJs.includes("MAX_MESH_BYTES"), "main.js does not check the size limit");
assert(!mainJs.includes("parseMesh(buffer"), "main.js still parses on the main thread");
assert(!mainJs.includes("boundaryEdges(parsed"), "main.js still computes boundary edges on the main thread");
assert(mainJs.includes("fixNonManifold"), "main.js does not pass fixNonManifold");
assert(mainJs.includes("weldDuplicates"), "main.js does not pass weldDuplicates");
assert(!mainJs.includes("probeRepair"), "main.js still probes/loads repair on page load");
assert(mainJs.includes("requestRender"), "main.js has no render-on-demand dirty flag");
assert(mainJs.includes("renderChecklist"), "main.js has no before/after checklist");
assert(mainJs.includes("Closed shell:"), "main.js has no closed-shell status");
assert(mainJs.includes("open intraoral scan"), "main.js closed-shell note missing");
assert(mainJs.includes("copyTextLayered"), "main.js has no layered copy fallback");
assert(mainJs.includes("execCommand"), "main.js has no legacy copy fallback");
assert(mainJs.includes("manual-copy"), "main.js has no manual-copy panel wiring");
assert(mainJs.includes("openInNewTab"), "main.js has no open-in-new-tab download fallback");
assert(mainJs.includes("afterMeshAsAsciiPly"), "main.js has no copy-PLY-as-text path");
assert(indexHtml.includes('id="manual-copy-text"'), "index.html has no manual-copy textarea");
assert(indexHtml.includes('id="copy-ply"'), "index.html has no copy-PLY button");
assert(indexHtml.includes("blob:"), "CSP does not allow blob: for downloads");
const stylesCss = readFileSync(path.join(viewer, "styles.css"), "utf-8");
assert(stylesCss.includes("prefers-color-scheme: dark"), "styles.css does not follow system colour scheme");
assert(!stylesCss.includes("#ff4d6d") && !stylesCss.includes("#ff4dff"), "styles.css still has glaring problem colours");
const viewJs = readFileSync(path.join(viewer, "js/view.js"), "utf-8");
assert(viewJs.includes("prefers-color-scheme: dark"), "view.js does not follow system colour scheme");
assert(!viewJs.includes("0xff4d6d") && !viewJs.includes("0xff4dff"), "view.js still has glaring problem colours");

const repairWorkerJs = readFileSync(path.join(viewer, "js/repair-worker.js"), "utf-8");
assert(repairWorkerJs.includes("MAX_MESH_BYTES"), "repair worker does not check the size limit");
assert(repairWorkerJs.includes("Boolean(message.fixNonManifold)"), "repair worker does not pass fixNonManifold");

for (const vendored of ["vendor/three.module.js", "vendor/controls/OrbitControls.js"]) {
    const file = path.join(viewer, vendored);
    assert(existsSync(file), `${vendored} is missing`);
    assert(readFileSync(file).length > 1000, `${vendored} looks empty`);
}
const orbitControls = readFileSync(path.join(viewer, "vendor/controls/OrbitControls.js"), "utf-8");
assert(orbitControls.includes("from 'three'"), "vendored OrbitControls does not import 'three'");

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

console.log("viewer smoke ok");
console.log(`demo vertices=42 faces=57 boundary_edges=${mesh.boundaryCount} limit_bytes=${MAX_MESH_BYTES}`);
