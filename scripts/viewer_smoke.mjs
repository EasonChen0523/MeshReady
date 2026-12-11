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

const { MAX_MESH_BYTES } = await import(pathToFileURL(path.join(viewer, "js/parse.js")).href);
assert(MAX_MESH_BYTES === 100 * 1024 * 1024, `MAX_MESH_BYTES is ${MAX_MESH_BYTES}`);

const indexHtml = readFileSync(path.join(viewer, "index.html"), "utf-8");
assert(!indexHtml.includes("cdn.jsdelivr.net"), "index.html still loads three.js from a CDN");
assert(!indexHtml.includes("https://cdn"), "index.html still references a CDN");
assert(indexHtml.includes('"three": "./vendor/three.module.js"'), "import map does not point at vendored three.js");
assert(indexHtml.includes('"three/addons/": "./vendor/"'), "import map does not point at vendored addons");
assert(indexHtml.includes('http-equiv="Content-Security-Policy"'), "index.html has no CSP");
assert(indexHtml.includes("default-src 'self'"), "CSP does not restrict to self");
assert(indexHtml.includes('id="cancel-repair"'), "index.html has no cancel button");

const mainJs = readFileSync(path.join(viewer, "js/main.js"), "utf-8");
assert(mainJs.includes("parse-worker.js"), "main.js does not use the parse worker");
assert(mainJs.includes("terminateRepairWorker"), "main.js has no repair cancel path");
assert(mainJs.includes("MAX_MESH_BYTES"), "main.js does not check the size limit");
assert(!mainJs.includes("parseMesh(buffer"), "main.js still parses on the main thread");
assert(!mainJs.includes("boundaryEdges(parsed"), "main.js still computes boundary edges on the main thread");

const repairWorkerJs = readFileSync(path.join(viewer, "js/repair-worker.js"), "utf-8");
assert(repairWorkerJs.includes("MAX_MESH_BYTES"), "repair worker does not check the size limit");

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
assert(mesh.formatLabel === "PLY ASCII", `demo format ${mesh.formatLabel}`);

console.log("viewer smoke ok");
console.log(`demo vertices=42 faces=57 boundary_edges=${mesh.boundaryCount} limit_bytes=${MAX_MESH_BYTES}`);
