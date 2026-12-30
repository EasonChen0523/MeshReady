// Parses STL/PLY files off the UI thread.
//
// The main thread posts the file bytes (structured-cloned, so the original
// ArrayBuffer stays usable for the repair step) and gets back the typed
// arrays the viewer draws, plus the boundary edges. Parsing a large file
// therefore no longer freezes the page; if the user loads another file
// while one is parsing, the main thread terminates this worker and starts
// a fresh one.

import { addedPatches, diagnoseMesh, parseMesh, problemEdges } from "./parse.js";

// Browsers deliver worker messages through the global onmessage /
// postMessage. Node's worker_threads (used by scripts/viewer_smoke.mjs)
// instead uses parentPort, so detect that first; in a browser the dynamic
// import fails and the globals below stay in use.
let post = (message, transfer) => globalThis.postMessage(message, transfer);
let setHandler = (handler) => {
    globalThis.onmessage = (event) => handler(event.data);
};
try {
    const { parentPort } = await import("node:worker_threads");
    if (parentPort) {
        post = (message, transfer) => parentPort.postMessage(message, transfer);
        setHandler = (handler) => parentPort.on("message", handler);
    }
} catch {
    // Not Node: keep the browser globals.
}

setHandler((message) => {
    if (!message || message.type !== "parse") {
        return;
    }
    try {
        const parsed = parseMesh(message.bytes, message.filename);
        const problem = problemEdges(parsed.positions, parsed.indices);
        const mesh = {
            positions: parsed.positions,
            indices: parsed.indices,
            added: parsed.added,
            boundary: problem.boundary,
            boundaryCount: problem.boundaryCount,
            boundaryTruncated: problem.boundaryTruncated,
            nonManifold: problem.nonManifold,
            nonManifoldCount: problem.nonManifoldCount,
            nonManifoldTruncated: problem.nonManifoldTruncated,
            formatLabel: parsed.formatLabel,
            diagnosis: diagnoseMesh(parsed.positions, parsed.indices, problem),
            patches: addedPatches(parsed.positions, parsed.indices, parsed.added),
        };
        const transfers = [mesh.positions.buffer, mesh.indices.buffer, mesh.boundary.buffer,
            mesh.nonManifold.buffer];
        if (mesh.added) {
            transfers.push(mesh.added.buffer);
        }
        post({ type: "parse", id: message.id, ok: true, mesh }, transfers);
    } catch (error) {
        post({
            type: "parse",
            id: message.id,
            ok: false,
            error: error && error.message ? error.message : "Could not read that mesh.",
        });
    }
});
