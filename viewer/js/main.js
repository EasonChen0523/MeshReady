import * as THREE from "three";
import { boundaryEdges, parseMesh } from "./parse.js";
import { createViewport } from "./view.js";

const beforeCanvas = document.querySelector("#before-canvas");
const afterCanvas = document.querySelector("#after-canvas");
const beforeView = createViewport(beforeCanvas);
const afterView = createViewport(afterCanvas);
const views = { before: beforeView, after: afterView };
const loaded = { before: null, after: null };
let beforeSource = null;
let beforeGeneration = 0;
let repairDownload = null;

const statusEl = document.querySelector("#status");
const addedHint = document.querySelector("#added-hint");
const reportBody = document.querySelector("#report-body");

const display = {
    wireframe: false,
    flat: false,
    showBoundary: true,
    showAdded: true,
};

let copying = false;

function linkCameras(source, dest) {
    source.controls.addEventListener("change", () => {
        if (copying) {
            return;
        }
        copying = true;
        dest.camera.position.copy(source.camera.position);
        dest.camera.quaternion.copy(source.camera.quaternion);
        dest.camera.up.copy(source.camera.up);
        dest.controls.target.copy(source.controls.target);
        dest.controls.update();
        copying = false;
    });
}

linkCameras(beforeView, afterView);
linkCameras(afterView, beforeView);

function setStatus(message, isError = false) {
    statusEl.textContent = message;
    statusEl.classList.toggle("error", isError);
}

function meshSummary(mesh, filename) {
    const vertices = mesh.positions.length / 3;
    const faces = mesh.indices.length / 3;
    const addedCount = mesh.added ? mesh.added.reduce((sum, value) => sum + (value ? 1 : 0), 0) : null;
    const parts = [
        filename,
        mesh.formatLabel,
        `${vertices} vertices`,
        `${faces} faces`,
        `${mesh.boundaryCount} boundary edges`,
    ];
    if (addedCount === null) {
        parts.push("no added property");
    } else {
        parts.push(`${addedCount} added`);
    }
    return parts.join(" · ");
}

function refreshHint() {
    const mesh = loaded.after;
    if (!mesh) {
        addedHint.textContent = "Added faces are read from a PLY added property.";
        return;
    }
    if (!mesh.added) {
        addedHint.textContent = "After has no added property. Write PLY with --mark-added.";
        return;
    }
    const count = mesh.added.reduce((sum, value) => sum + (value ? 1 : 0), 0);
    addedHint.textContent = count === 1 ? "1 face marked added." : `${count} faces marked added.`;
}

function applyDisplay() {
    beforeView.setDisplay(display);
    afterView.setDisplay(display);
    refreshHint();
}

function showMesh(slot, mesh, filename) {
    loaded[slot] = mesh;
    views[slot].setMesh({
        positions: mesh.positions,
        indices: mesh.indices,
        added: mesh.added,
        boundary: mesh.boundary,
    });
    document.querySelector(`#${slot}-meta`).textContent = meshSummary(mesh, filename);
    refreshHint();
}

async function loadMeshFile(slot, file) {
    const name = file.name || "mesh";
    if (name.toLowerCase().endsWith(".json")) {
        setStatus("JSON reports go in the report panel.", true);
        return;
    }
    try {
        const buffer = await file.arrayBuffer();
        const parsed = parseMesh(buffer, name);
        const boundary = boundaryEdges(parsed.positions, parsed.indices);
        parsed.boundary = boundary.positions;
        parsed.boundaryCount = boundary.count;
        if (slot === "before") {
            beforeSource = { bytes: buffer, filename: name };
            beforeGeneration += 1;
        }
        showMesh(slot, parsed, name);
        setStatus(`Loaded ${name} into ${slot === "before" ? "Before" : "After"}.`);
        fit();
    } catch (error) {
        setStatus(error.message || "Could not read that mesh.", true);
    }
}

function clearReport(message) {
    reportBody.replaceChildren();
    const note = document.createElement("p");
    note.className = "meta";
    note.textContent = message;
    reportBody.appendChild(note);
}

function addRow(list, label, value) {
    const row = document.createElement("div");
    row.className = "stat";
    const dt = document.createElement("dt");
    dt.textContent = label;
    const dd = document.createElement("dd");
    dd.textContent = value;
    row.append(dt, dd);
    list.appendChild(row);
}

function showReport(text, filename, extras = null) {
    let data;
    try {
        data = JSON.parse(text);
    } catch (error) {
        clearReport("That file is not JSON.");
        setStatus("Could not parse the report.", true);
        return false;
    }
    if (!data || typeof data !== "object" || Array.isArray(data)) {
        clearReport("That JSON is not a MeshReady report.");
        return false;
    }
    reportBody.replaceChildren();
    const title = document.createElement("p");
    title.className = "meta";
    title.textContent = filename;
    reportBody.appendChild(title);
    const list = document.createElement("dl");
    if (extras && Number.isFinite(extras.elapsedMs)) {
        addRow(list, "Elapsed", `${Math.round(extras.elapsedMs)} ms`);
    }
    const fields = [
        ["input", "Input"],
        ["output", "Output"],
        ["input_format", "Input format"],
        ["output_format", "Output format"],
        ["vertices", "Vertices"],
        ["faces", "Faces"],
        ["edges", "Edges"],
        ["boundary_loops", "Boundary loops"],
        ["components", "Components"],
        ["non_manifold_edges", "Non-manifold edges"],
        ["degenerate_faces_skipped", "Degenerate faces skipped"],
    ];
    for (const [key, label] of fields) {
        if (data[key] !== undefined && data[key] !== null) {
            addRow(list, label, String(data[key]));
        }
    }
    const repairs = data.repairs;
    if (repairs && typeof repairs === "object") {
        const fill = repairs.fill_small_holes;
        if (fill === "off" || fill === undefined) {
            addRow(list, "Hole filling", "off");
        } else if (typeof fill === "object") {
            addRow(list, "Hole filling", String(fill.status || "applied"));
            for (const [key, label] of [
                ["max_boundary_edges", "Max boundary edges"],
                ["boundary_loops_found", "Loops found"],
                ["holes_filled", "Holes filled"],
                ["holes_skipped", "Holes skipped"],
                ["faces_added", "Faces added"],
                ["vertices_added", "Vertices added"],
                ["largest_boundary_preserved", "Largest boundary kept"],
            ]) {
                if (fill[key] !== undefined) {
                    addRow(list, label, String(fill[key]));
                }
            }
            if (Array.isArray(fill.skipped)) {
                const summary = fill.skipped.length === 0
                    ? "none"
                    : fill.skipped
                        .map((item) => `${item.edge_count} ${item.reason}`)
                        .join("; ");
                addRow(list, "Skipped loops", summary);
            }
        }
        if (repairs.remove_small_components !== undefined) {
            addRow(list, "Remove components", String(repairs.remove_small_components));
        }
        if (repairs.fix_non_manifold !== undefined) {
            addRow(list, "Fix non-manifold", String(repairs.fix_non_manifold));
        }
    }
    if (!list.childElementCount) {
        clearReport("That JSON has no MeshReady stats.");
        return false;
    }
    reportBody.appendChild(list);
    if (!(extras && Number.isFinite(extras.elapsedMs))) {
        setStatus(`Loaded report ${filename}.`);
    }
    return true;
}

async function loadReportFile(file) {
    const name = file.name || "report.json";
    if (!name.toLowerCase().endsWith(".json") && file.type && !file.type.includes("json")) {
        setStatus("Drop STL or PLY files on Before or After.", true);
        return;
    }
    try {
        showReport(await file.text(), name);
    } catch (error) {
        setStatus(error.message || "Could not read the report.", true);
    }
}

function unionBounds() {
    const box = new THREE.Box3();
    let any = false;
    for (const slot of ["before", "after"]) {
        const bounds = views[slot].bounds();
        if (bounds && !bounds.isEmpty()) {
            box.union(bounds);
            any = true;
        }
    }
    return any ? box : null;
}

function fit() {
    beforeView.resize();
    afterView.resize();
    const box = unionBounds();
    if (!box) {
        setStatus("Load a mesh before fitting the view.", true);
        return false;
    }
    const center = box.getCenter(new THREE.Vector3());
    const size = box.getSize(new THREE.Vector3());
    const radius = Math.max(size.length() * 0.5, 1e-3);
    const fov = (beforeView.camera.fov * Math.PI) / 180;
    const aspect = Math.min(beforeView.camera.aspect || 1, afterView.camera.aspect || 1);
    const distance = (radius / Math.sin(fov / 2)) * (aspect < 1 ? 1 / aspect : 1) * 1.15;
    const position = new THREE.Vector3(
        center.x + distance * 0.7,
        center.y - distance * 0.82,
        center.z + distance * 0.5,
    );
    for (const view of [beforeView, afterView]) {
        view.camera.near = Math.max(distance / 400, 1e-4);
        view.camera.far = distance * 40;
        view.place(position, center);
    }
    return true;
}

function bindDrop(element, onFile) {
    element.addEventListener("dragover", (event) => {
        event.preventDefault();
        element.classList.add("drag");
    });
    element.addEventListener("dragleave", (event) => {
        if (!element.contains(event.relatedTarget)) {
            element.classList.remove("drag");
        }
    });
    element.addEventListener("drop", (event) => {
        event.preventDefault();
        element.classList.remove("drag");
        const file = event.dataTransfer.files && event.dataTransfer.files[0];
        if (file) {
            onFile(file);
        }
    });
}

function bindFileInput(input, onFile) {
    input.addEventListener("change", () => {
        const file = input.files && input.files[0];
        input.value = "";
        if (file) {
            onFile(file);
        }
    });
}

bindDrop(document.querySelector("#before-pane"), (file) => loadMeshFile("before", file));
bindDrop(document.querySelector("#after-pane"), (file) => loadMeshFile("after", file));
bindDrop(document.querySelector("#report-pane"), loadReportFile);
bindFileInput(document.querySelector("#before-file"), (file) => loadMeshFile("before", file));
bindFileInput(document.querySelector("#after-file"), (file) => loadMeshFile("after", file));
bindFileInput(document.querySelector("#report-file"), loadReportFile);

window.addEventListener("dragover", (event) => event.preventDefault());
window.addEventListener("drop", (event) => event.preventDefault());

document.querySelector("#wireframe").addEventListener("change", (event) => {
    display.wireframe = event.target.checked;
    applyDisplay();
});
document.querySelector("#flat").addEventListener("change", (event) => {
    display.flat = event.target.checked;
    applyDisplay();
});
document.querySelector("#boundary").addEventListener("change", (event) => {
    display.showBoundary = event.target.checked;
    applyDisplay();
});
document.querySelector("#added").addEventListener("change", (event) => {
    display.showAdded = event.target.checked;
    applyDisplay();
});
document.querySelector("#fit").addEventListener("click", () => {
    if (fit()) {
        setStatus("Framed both views.");
    }
});
document.querySelector("#load-demo").addEventListener("click", () => {
    loadDemo();
});

async function fetchBuffer(url) {
    const response = await fetch(url);
    if (!response.ok) {
        throw new Error(`Could not fetch ${url} (${response.status}).`);
    }
    return response.arrayBuffer();
}

async function loadDemo() {
    setStatus("Loading the synthetic demo…");
    try {
        const [beforeBuffer, afterBuffer, reportText] = await Promise.all([
            fetchBuffer("demo/before.ply"),
            fetchBuffer("demo/after.ply"),
            fetch("demo/report.json").then((response) => {
                if (!response.ok) {
                    throw new Error(`Could not fetch demo/report.json (${response.status}).`);
                }
                return response.text();
            }),
        ]);
        const before = parseMesh(beforeBuffer, "before.ply");
        const after = parseMesh(afterBuffer, "after.ply");
        const beforeBoundary = boundaryEdges(before.positions, before.indices);
        const afterBoundary = boundaryEdges(after.positions, after.indices);
        before.boundary = beforeBoundary.positions;
        before.boundaryCount = beforeBoundary.count;
        after.boundary = afterBoundary.positions;
        after.boundaryCount = afterBoundary.count;
        beforeSource = { bytes: beforeBuffer, filename: "before.ply" };
        beforeGeneration += 1;
        showMesh("before", before, "before.ply");
        showMesh("after", after, "after.ply");
        showReport(reportText, "report.json");
        fit();
        setStatus("Loaded the synthetic demo. The grid patch is not a scan, and nothing was uploaded.");
        requestAnimationFrame(() => {
            beforeView.render();
            afterView.render();
            requestAnimationFrame(() => {
                window.__meshreadyReady = true;
            });
        });
    } catch (error) {
        setStatus(`${error.message} Serve this folder with python3 -m http.server.`, true);
    }
}

function frame() {
    requestAnimationFrame(frame);
    beforeView.resize();
    afterView.resize();
    beforeView.render();
    afterView.render();
}

let worker = null;
let requestId = 0;
const pending = new Map();

function setRepairNote(message) {
    const note = document.querySelector("#repair-note");
    note.textContent = message || "";
    note.classList.toggle("error", Boolean(message));
}

function rejectPending(error) {
    for (const entry of pending.values()) {
        entry.reject(error);
    }
    pending.clear();
}

function attachWorker(next) {
    next.onmessage = (event) => {
        const data = event.data || {};
        const entry = pending.get(data.id);
        if (!entry) {
            return;
        }
        pending.delete(data.id);
        entry.resolve(data);
    };
    next.onerror = (event) => {
        const detail = event.message ? `Repair stopped: ${event.message}` : "Repair stopped. The mesh may be too large for this browser.";
        event.preventDefault();
        if (worker === next) {
            worker = null;
        }
        next.terminate();
        rejectPending(new Error(detail));
    };
}

function ensureWorker() {
    if (!worker) {
        worker = new Worker(new URL("./repair-worker.js", import.meta.url), { type: "module" });
        attachWorker(worker);
    }
    return worker;
}

function callWorker(message, transfer) {
    const id = ++requestId;
    const payload = { ...message, id };
    return new Promise((resolve, reject) => {
        pending.set(id, { resolve, reject });
        ensureWorker().postMessage(payload, transfer || []);
    });
}

function readMaxEdges() {
    const value = document.querySelector("#max-edges").value.trim();
    if (!/^\d+$/.test(value)) {
        throw new Error("Max hole edges must be a whole number, 0 or greater.");
    }
    const parsed = Number(value);
    if (!Number.isSafeInteger(parsed) || parsed > 2147483647) {
        throw new Error("Max hole edges is too large.");
    }
    return parsed;
}

function downloadBlob(bytes, filename, type) {
    const blob = new Blob([bytes], { type });
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = filename;
    document.body.appendChild(link);
    link.click();
    link.remove();
    URL.revokeObjectURL(url);
}

async function runRepair() {
    const button = document.querySelector("#repair");
    if (button.disabled) {
        return;
    }
    if (!beforeSource) {
        setStatus("Load a mesh in Before before repairing.", true);
        return;
    }
    let maxBoundaryEdges;
    try {
        maxBoundaryEdges = readMaxEdges();
    } catch (error) {
        setStatus(error.message, true);
        return;
    }
    const generation = beforeGeneration;
    const filename = beforeSource.filename;
    button.disabled = true;
    button.textContent = "Repairing…";
    setStatus("Repairing the Before mesh in this browser…");
    const started = performance.now();
    try {
        const copy = beforeSource.bytes.slice(0);
        const result = await callWorker({
            type: "repair",
            bytes: copy,
            filename,
            maxBoundaryEdges,
        }, [copy]);
        if (generation !== beforeGeneration) {
            setStatus("Repair finished after Before changed, so that result was not shown.");
            return;
        }
        const elapsedMs = performance.now() - started;
        if (!result.ok) {
            setStatus(result.error || "Repair failed.", true);
            if (result.error && result.error.includes("In-browser repair is unavailable")) {
                setRepairNote(result.error);
            }
            return;
        }
        repairDownload = {
            ply: result.ply,
            report: result.reportJson,
            outputName: result.outputName || "repaired.ply",
        };
        document.querySelector("#download-bar").hidden = false;
        const reported = showReport(result.reportJson, "report.json", { elapsedMs });
        if (result.mesh) {
            showMesh("after", result.mesh, repairDownload.outputName);
            fit();
        }
        const ms = Math.round(elapsedMs);
        if (result.displayError) {
            setStatus(`Repaired in ${ms} ms, but the result could not be shown. ${result.displayError}`, true);
        } else if (reported) {
            setStatus(`Repaired ${filename} in ${ms} ms. The PLY and the report stay in this browser.`);
        }
    } catch (error) {
        setStatus(error.message || "Repair failed.", true);
    } finally {
        button.disabled = false;
        button.textContent = "Repair";
    }
}

async function probeRepair() {
    setRepairNote("Checking the in-browser repair module…");
    try {
        const result = await callWorker({ type: "ping" });
        if (result.ok) {
            setRepairNote("");
        } else {
            setRepairNote(result.error || "In-browser repair is unavailable.");
        }
    } catch (error) {
        setRepairNote(error.message || "In-browser repair is unavailable.");
    }
}

document.querySelector("#repair").addEventListener("click", () => {
    runRepair();
});
document.querySelector("#download-ply").addEventListener("click", () => {
    if (!repairDownload) {
        return;
    }
    downloadBlob(repairDownload.ply, repairDownload.outputName, "application/octet-stream");
});
document.querySelector("#download-report").addEventListener("click", () => {
    if (!repairDownload) {
        return;
    }
    downloadBlob(new TextEncoder().encode(repairDownload.report), "report.json", "application/json");
});

window.__meshreadyBooted = true;
applyDisplay();
frame();
loadDemo();
probeRepair();
