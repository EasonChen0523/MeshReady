// Repair runs off the UI thread. The page posts the original file bytes and
// reads back PLY bytes, the JSON report, and arrays the viewer can draw.
// Nothing in this worker is uploaded.

import { boundaryEdges, MAX_MESH_BYTES, parseMesh } from "./parse.js";

let modulePromise = null;
let chain = Promise.resolve();

function unavailableMessage(error) {
    const detail = error && error.message ? error.message : "The repair module failed to load.";
    return `In-browser repair is unavailable (${detail}). Build it with scripts/build_wasm.sh and serve this folder over HTTP, or use the meshready command-line tool. Files stay in this browser.`;
}

function loadModule() {
    if (!modulePromise) {
        modulePromise = (async () => {
            let imported;
            try {
                imported = await import("../wasm/meshready.js");
            } catch (error) {
                modulePromise = null;
                throw error;
            }
            const create = imported.default;
            if (typeof create !== "function") {
                modulePromise = null;
                throw new Error("viewer/wasm/meshready.js did not export a loader");
            }
            try {
                return await create({
                    locateFile(file) {
                        return new URL(`../wasm/${file}`, import.meta.url).href;
                    },
                });
            } catch (error) {
                modulePromise = null;
                throw error;
            }
        })();
    }
    return modulePromise;
}

async function handle(message) {
    if (!message || message.type === "ping") {
        try {
            await loadModule();
            globalThis.postMessage({ type: "ping", id: message.id, ok: true });
        } catch (error) {
            globalThis.postMessage({
                type: "ping",
                id: message.id,
                ok: false,
                error: unavailableMessage(error),
            });
        }
        return;
    }
    if (message.type !== "repair") {
        return;
    }
    // Reject oversized input before loading the WebAssembly module or
    // copying the bytes into its memory. The same 100 MB limit is checked
    // in the main thread and again inside repairMesh(); this is the
    // earliest point that can stop a repair the main thread did not start.
    // Cancellation is done by the main thread with worker.terminate(),
    // because a synchronous repairMesh() call cannot process a message
    // while it runs.
    if (message.bytes && message.bytes.byteLength > MAX_MESH_BYTES) {
        globalThis.postMessage({
            type: "repair",
            id: message.id,
            ok: false,
            error: `Mesh file is too large for in-browser repair (limit 100 MB, got ${(message.bytes.byteLength / (1024 * 1024)).toFixed(1)} MB).`,
        });
        return;
    }
    let ready;
    try {
        ready = await loadModule();
    } catch (error) {
        globalThis.postMessage({
            type: "repair",
            id: message.id,
            ok: false,
            error: unavailableMessage(error),
        });
        return;
    }
    try {
        const input = new Uint8Array(message.bytes);
        const result = ready.repairMesh(input, message.filename, message.maxBoundaryEdges | 0,
            Boolean(message.removeFloating));
        if (!result || !result.ok) {
            globalThis.postMessage({
                type: "repair",
                id: message.id,
                ok: false,
                error: (result && result.error) || "Repair failed.",
            });
            return;
        }
        const ply = new Uint8Array(result.ply);
        let mesh = null;
        let displayError = "";
        try {
            const parsed = parseMesh(ply, result.outputName || "repaired.ply");
            const boundary = boundaryEdges(parsed.positions, parsed.indices);
            mesh = {
                positions: parsed.positions,
                indices: parsed.indices,
                added: parsed.added,
                boundary: boundary.positions,
                boundaryCount: boundary.count,
                formatLabel: parsed.formatLabel,
            };
        } catch (error) {
            displayError = error.message || "Could not display the repaired mesh.";
        }
        const transfers = [ply.buffer];
        if (mesh) {
            transfers.push(mesh.positions.buffer, mesh.indices.buffer, mesh.boundary.buffer);
            if (mesh.added) {
                transfers.push(mesh.added.buffer);
            }
        }
        globalThis.postMessage({
            type: "repair",
            id: message.id,
            ok: true,
            displayError,
            reportJson: result.reportJson,
            outputName: result.outputName,
            ply,
            mesh,
        }, transfers);
    } catch (error) {
        globalThis.postMessage({
            type: "repair",
            id: message.id,
            ok: false,
            error: error && error.message ? error.message : "Repair failed.",
        });
    }
}

globalThis.onmessage = (event) => {
    const message = event.data;
    chain = chain.then(() => handle(message)).catch(() => {});
};
