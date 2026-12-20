import * as THREE from "three";
import { MAX_MESH_BYTES } from "./parse.js";
import { createViewport } from "./view.js";

const beforeCanvas = document.querySelector("#before-canvas");
const afterCanvas = document.querySelector("#after-canvas");
const beforeView = createViewport(beforeCanvas, () => requestRender());
const afterView = createViewport(afterCanvas, () => requestRender());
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

// Render on demand: the frame loop below only draws when something marked
// the scene dirty. Damping is off, so a still camera needs no redraws;
// every camera move (OrbitControls dispatches "change", including the
// linked view and double-click focus), resize, display toggle, mesh load,
// fit/focus, and repair result marks it dirty again.
let renderDirty = true;

function requestRender() {
    renderDirty = true;
}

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
beforeView.controls.addEventListener("change", requestRender);
afterView.controls.addEventListener("change", requestRender);
window.addEventListener("resize", requestRender);
document.addEventListener("visibilitychange", requestRender);
beforeCanvas.addEventListener("webglcontextrestored", requestRender);
afterCanvas.addEventListener("webglcontextrestored", requestRender);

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
        `${mesh.nonManifoldCount || 0} non-manifold edges`,
    ];
    if (mesh.boundaryTruncated || mesh.nonManifoldTruncated) {
        parts.push("problem-edge drawing capped at 200,000 segments per kind");
    }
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
    requestRender();
}

function showMesh(slot, mesh, filename) {
    loaded[slot] = mesh;
    views[slot].setMesh({
        positions: mesh.positions,
        indices: mesh.indices,
        added: mesh.added,
        boundary: mesh.boundary,
        nonManifold: mesh.nonManifold,
    });
    document.querySelector(`#${slot}-meta`).textContent = meshSummary(mesh, filename);
    refreshHint();
    requestRender();
}

// Parsing runs in a dedicated worker so a large file cannot freeze the
// page. The file bytes are structured-cloned into the worker, so the
// original buffer stays usable as the repair input. Loading another file
// while one is parsing terminates the old worker and starts a fresh one.
let parseWorker = null;
let parseRequestId = 0;
const parsePending = new Map();

function ensureParseWorker() {
    if (!parseWorker) {
        parseWorker = new Worker(new URL("./parse-worker.js", import.meta.url), { type: "module" });
        parseWorker.onmessage = (event) => {
            const data = event.data || {};
            const entry = parsePending.get(data.id);
            if (!entry) {
                return;
            }
            parsePending.delete(data.id);
            if (data.ok) {
                entry.resolve(data.mesh);
            } else {
                entry.reject(new Error(data.error || "Could not read that mesh."));
            }
        };
        parseWorker.onerror = () => {
            const detail = new Error("Parsing stopped. The mesh may be too large for this browser.");
            if (parseWorker) {
                parseWorker.terminate();
                parseWorker = null;
            }
            for (const entry of parsePending.values()) {
                entry.reject(detail);
            }
            parsePending.clear();
        };
    }
    return parseWorker;
}

function terminateParseWorker() {
    if (parseWorker) {
        parseWorker.terminate();
        parseWorker = null;
    }
    for (const entry of parsePending.values()) {
        entry.reject(new Error("Parsing stopped."));
    }
    parsePending.clear();
}

function parseMeshInWorker(buffer, filename) {
    const id = ++parseRequestId;
    return new Promise((resolve, reject) => {
        parsePending.set(id, { resolve, reject });
        ensureParseWorker().postMessage({ type: "parse", id, bytes: buffer, filename });
    });
}

async function loadMeshFile(slot, file) {
    const name = file.name || "mesh";
    if (name.toLowerCase().endsWith(".json")) {
        setStatus("JSON reports go in the report panel.", true);
        return;
    }
    if (file.size > MAX_MESH_BYTES) {
        const sizeMb = (file.size / (1024 * 1024)).toFixed(1);
        const proceed = window.confirm(
            `This file is ${sizeMb} MB, over the 100 MB viewer limit. ` +
            "It may be slow or use a lot of memory. Load it anyway?",
        );
        if (!proceed) {
            setStatus(`Skipped ${name}: over the 100 MB viewer limit.`, true);
            return;
        }
    }
    terminateParseWorker();
    setStatus(`Parsing ${name}…`);
    try {
        const buffer = await file.arrayBuffer();
        const parsed = await parseMeshInWorker(buffer, name);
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


// Before/after health-check table from the report's checklist section.
// Status judges the After side: pass when the problem count is gone,
// warn when it remains. Boundary rows are the exception: an intraoral
// scan is an open surface, so a remaining boundary is expected (the
// largest true boundary is preserved on purpose) and is marked as such
// instead of as a failure.
function checklistStatus(row, before, after, data) {
    const value = after[row.key];
    if (!Number.isFinite(value)) {
        return ["—", "info"];
    }
    switch (row.key) {
    case "non_manifold_edges":
        return value === 0 ? ["✓ pass", "pass"] : ["⚠ warn", "warn"];
    case "exact_duplicate_vertices":
    case "near_duplicate_vertices":
        return value === 0 ? ["✓ pass", "pass"] : ["⚠ warn", "warn"];
    case "components":
        return value === 1 ? ["✓ pass", "pass"] : ["⚠ warn", "warn"];
    case "boundary_loops":
    case "boundary_edges": {
        if (value === 0) {
            return ["✓ pass", "pass"];
        }
        const fill = data.repairs && data.repairs.fill_small_holes;
        if (fill && typeof fill === "object" && fill.largest_boundary_preserved) {
            return ["open, expected", "info"];
        }
        return ["⚠ open", "warn"];
    }
    default:
        return ["—", "info"];
    }
}

function duplicateValue(side, key) {
    const duplicates = side && side.duplicate_points;
    if (!duplicates || !Number.isFinite(duplicates[key])) {
        return "—";
    }
    const groupsKey = key.replace("_vertices", "_groups");
    return Number.isFinite(duplicates[groupsKey])
        ? `${duplicates[key]} (${duplicates[groupsKey]} groups)`
        : String(duplicates[key]);
}

function renderChecklist(data) {
    const checklist = data.checklist;
    const wrap = document.createElement("div");
    wrap.className = "checklist-wrap";
    const after = checklist && checklist.after ? checklist.after : data;
    const closed = typeof after.closed_shell === "boolean"
        ? after.closed_shell
        : Number(after.faces) > 0 && Number(after.boundary_loops) === 0 &&
            Number(after.non_manifold_edges) === 0;
    const banner = document.createElement("div");
    banner.className = "closed-shell";
    const heading = document.createElement("strong");
    heading.textContent = `Closed shell: ${closed ? "yes" : "no"}`;
    const note = document.createElement("span");
    note.className = "note";
    note.textContent = closed
        ? "No boundary loops and no non-manifold edges."
        : "An open intraoral scan surface is expected to stay open: the largest true " +
            "boundary is preserved on purpose and is not by itself a defect.";
    banner.append(heading, note);
    wrap.appendChild(banner);
    if (!checklist || !checklist.before || !checklist.after) {
        return wrap;
    }
    const before = checklist.before;
    const rows = [
        { key: "vertices", label: "Vertices" },
        { key: "faces", label: "Faces" },
        { key: "boundary_loops", label: "Boundary loops" },
        { key: "boundary_edges", label: "Boundary edges" },
        { key: "non_manifold_edges", label: "Non-manifold edges" },
        { key: "exact_duplicate_vertices", label: "Duplicate points (exact)", duplicate: true },
        { key: "near_duplicate_vertices", label: "Duplicate points (near)", duplicate: true },
        { key: "components", label: "Components" },
    ];
    const table = document.createElement("table");
    table.className = "checklist";
    const head = document.createElement("thead");
    const headRow = document.createElement("tr");
    for (const text of ["Check", "Before", "After", "Status"]) {
        const cell = document.createElement("th");
        cell.textContent = text;
        headRow.appendChild(cell);
    }
    head.appendChild(headRow);
    table.appendChild(head);
    const body = document.createElement("tbody");
    const flatAfter = {
        ...after,
        exact_duplicate_vertices: after.duplicate_points
            ? after.duplicate_points.exact_duplicate_vertices : undefined,
        near_duplicate_vertices: after.duplicate_points
            ? after.duplicate_points.near_duplicate_vertices : undefined,
    };
    for (const row of rows) {
        const tr = document.createElement("tr");
        const label = document.createElement("td");
        label.textContent = row.label;
        const beforeCell = document.createElement("td");
        beforeCell.textContent = row.duplicate
            ? duplicateValue(before, row.key)
            : (Number.isFinite(before[row.key]) ? String(before[row.key]) : "—");
        const afterCell = document.createElement("td");
        afterCell.textContent = row.duplicate
            ? duplicateValue(after, row.key)
            : (Number.isFinite(after[row.key]) ? String(after[row.key]) : "—");
        const [statusText, statusKind] = checklistStatus(row, before, flatAfter, data);
        const status = document.createElement("td");
        status.className = `status status-${statusKind}`;
        status.textContent = statusText;
        tr.append(label, beforeCell, afterCell, status);
        body.appendChild(tr);
    }
    table.appendChild(body);
    wrap.appendChild(table);
    return wrap;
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
    reportBody.appendChild(renderChecklist(data));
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
        ["boundary_edges", "Boundary edges"],
        ["closed_shell", "Closed shell"],
        ["degenerate_faces_skipped", "Degenerate faces skipped"],
    ];
    for (const [key, label] of fields) {
        if (data[key] !== undefined && data[key] !== null) {
            addRow(list, label, String(data[key]));
        }
    }
    const diagnosis = data.diagnosis && data.diagnosis.duplicate_points;
    if (diagnosis && typeof diagnosis === "object") {
        for (const [key, label] of [
            ["exact_duplicate_groups", "Duplicate points (exact groups)"],
            ["exact_duplicate_vertices", "Duplicate points (exact vertices)"],
            ["near_duplicate_groups", "Duplicate points (near groups)"],
            ["near_duplicate_vertices", "Duplicate points (near vertices)"],
            ["epsilon", "Duplicate-point epsilon"],
        ]) {
            if (diagnosis[key] !== undefined) {
                addRow(list, label, String(diagnosis[key]));
            }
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
                ["rim_spike_faces_removed", "Rim spikes removed"],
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
        const welded = repairs.weld_duplicate_points;
        if (welded !== undefined) {
            if (welded === "off" || typeof welded !== "object") {
                addRow(list, "Weld duplicate points", String(welded));
            } else {
                addRow(list, "Weld duplicate points", String(welded.status || "applied"));
                if (welded.vertices_merged !== undefined) {
                    addRow(list, "Vertices merged", String(welded.vertices_merged));
                }
                if (welded.faces_removed !== undefined) {
                    addRow(list, "Weld faces removed", String(welded.faces_removed));
                }
            }
        }
        const removed = repairs.remove_small_components;
        if (removed !== undefined) {
            if (removed === "off" || typeof removed !== "object") {
                addRow(list, "Remove components", String(removed));
            } else {
                addRow(list, "Remove components", String(removed.status || "applied"));
                if (removed.components_removed !== undefined) {
                    addRow(list, "Components removed", String(removed.components_removed));
                }
                if (removed.faces_removed !== undefined) {
                    addRow(list, "Faces removed", String(removed.faces_removed));
                }
            }
        }
        const fixed = repairs.fix_non_manifold;
        if (fixed !== undefined) {
            if (fixed === "off" || typeof fixed !== "object") {
                addRow(list, "Fix non-manifold", String(fixed));
            } else {
                addRow(list, "Fix non-manifold", String(fixed.status || "applied"));
                if (fixed.non_manifold_edges_fixed !== undefined) {
                    addRow(list, "Non-manifold edges fixed", String(fixed.non_manifold_edges_fixed));
                }
            }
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
    requestRender();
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
document.querySelector("#focus-holes").addEventListener("click", () => {
    const box = beforeView.boundaryBounds() || afterView.boundaryBounds();
    if (!box) {
        setStatus("No boundary edges to focus. Load a mesh with holes first.", true);
        return;
    }
    const center = box.getCenter(new THREE.Vector3());
    const size = box.getSize(new THREE.Vector3());
    const radius = Math.max(size.length() * 0.5, 1e-3);
    const fov = (beforeView.camera.fov * Math.PI) / 180;
    const distance = (radius / Math.sin(fov / 2)) * 1.4;
    const direction = beforeView.camera.position.clone()
        .sub(beforeView.controls.target).normalize();
    const position = center.clone().add(direction.multiplyScalar(distance));
    for (const view of [beforeView, afterView]) {
        view.camera.near = Math.max(distance / 400, 1e-4);
        view.camera.far = distance * 100;
        view.place(position, center);
    }
    requestRender();
    setStatus("Focused on the boundary edges. Double-click a hole to centre it, wheel to zoom closer.");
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
        const [before, after] = await Promise.all([
            parseMeshInWorker(beforeBuffer, "before.ply"),
            parseMeshInWorker(afterBuffer, "after.ply"),
        ]);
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
    // resize() reports whether the canvas size or pixel ratio changed, so
    // layout changes redraw even without a window resize event.
    const resizedBefore = beforeView.resize();
    const resizedAfter = afterView.resize();
    if (!renderDirty && !resizedBefore && !resizedAfter) {
        return;
    }
    renderDirty = false;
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

// Cancelling a repair terminates the worker: a synchronous repairMesh()
// call cannot process a message while it runs, so terminate() is the only
// reliable stop. The next repair creates a fresh worker, which reloads the
// WebAssembly module; the Before mesh and the page state are untouched.
function terminateRepairWorker() {
    if (worker) {
        worker.terminate();
        worker = null;
    }
    rejectPending(new Error("Repair cancelled."));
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
    if (!Number.isSafeInteger(parsed) || parsed > 512) {
        throw new Error("Max hole edges must be at most 512.");
    }
    return parsed;
}

let downloadUrls = [];
let plyBlobUrl = null;
let reportBlobUrl = null;

function formatBytes(bytes) {
    if (bytes < 1024) return `${bytes} B`;
    if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
    return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
}

function prepareDownloadLinks() {
    // Layered download paths, because an embedding frame can silently
    // block each one: (1) real anchors the user clicks directly (also
    // right-clickable for "Save link as..."), (2) open the blob in a
    // new tab and save from there, (3) copy as text / manual-copy panel.
    // A programmatic click and the File System Access picker were both
    // silently blocked inside the Muse share frame, so neither is used.
    for (const url of downloadUrls) {
        URL.revokeObjectURL(url);
    }
    downloadUrls = [];
    plyBlobUrl = null;
    reportBlobUrl = null;
    document.querySelector("#manual-copy").hidden = true;
    if (!repairDownload) {
        return;
    }
    plyBlobUrl = URL.createObjectURL(new Blob([repairDownload.ply], { type: "application/octet-stream" }));
    reportBlobUrl = URL.createObjectURL(new Blob([repairDownload.report], { type: "application/json" }));
    downloadUrls = [plyBlobUrl, reportBlobUrl];
    const plyLink = document.querySelector("#download-ply");
    plyLink.href = plyBlobUrl;
    plyLink.download = repairDownload.outputName;
    plyLink.textContent = `Download repaired PLY (${formatBytes(repairDownload.ply.byteLength)})`;
    const reportLink = document.querySelector("#download-report");
    // The report is small, so a data: URI also works where blob:
    // downloads are blocked but data: is allowed; keep blob: as the
    // href (no size limit) and offer data: via the open-tab fallback.
    reportLink.href = reportBlobUrl;
    reportLink.download = "report.json";
    reportLink.textContent = `Download report.json (${formatBytes(new Blob([repairDownload.report]).size)})`;
    document.querySelector("#copy-ply").textContent =
        `Copy PLY as text (${formatBytes(repairDownload.ply.byteLength)} binary)`;
}

function openInNewTab(url, label) {
    if (!url) {
        setStatus(`No ${label} yet. Run Repair first.`, true);
        return;
    }
    const opened = window.open(url, "_blank", "noopener");
    if (opened) {
        setStatus(`Opened the ${label} in a new tab. Save it from there (Ctrl+S / Cmd+S), then rename it if needed.`);
    } else {
        setStatus(`The frame blocked opening a new tab too. Right-click the download link and choose “Save link as…”, copy the text instead, or open this viewer directly (not embedded) and repair again.`, true);
    }
}

// Clipboard layers: async Clipboard API -> legacy execCommand on a
// textarea -> leave the text selected in the manual-copy panel for
// Ctrl+C / Cmd+C. Embedding frames commonly deny clipboard-write, and
// the async API also rejects when the document is not focused.
async function copyTextLayered(text, label) {
    if (navigator.clipboard && window.isSecureContext) {
        try {
            await navigator.clipboard.writeText(text);
            document.querySelector("#manual-copy").hidden = true;
            setStatus(`${label} copied to the clipboard (${formatBytes(new Blob([text]).size)}).`);
            return true;
        } catch (error) {
            // fall through to the textarea layers
        }
    }
    const panel = document.querySelector("#manual-copy");
    const area = document.querySelector("#manual-copy-text");
    area.value = text;
    panel.hidden = false;
    area.focus();
    area.select();
    let copied = false;
    try {
        copied = document.execCommand("copy");
    } catch (error) {
        copied = false;
    }
    if (copied) {
        setStatus(`${label} copied to the clipboard (${formatBytes(new Blob([text]).size)}).`);
        return true;
    }
    document.querySelector("#manual-copy-note").textContent =
        `Copy was blocked by the frame. The ${label} text below is selected: press Ctrl+C (or Cmd+C on Mac) to copy it manually, then paste it into a file.`;
    setStatus(`Copy was blocked by the frame. The ${label} is selected in the panel below: press Ctrl+C / Cmd+C.`, true);
    return false;
}

// ASCII PLY built from the displayed After mesh, for copy-as-text. The
// downloadable PLY stays binary; this text form is larger and float32
// precision, but pastes into a .ply file that CAD tools can read.
function afterMeshAsAsciiPly() {
    const mesh = loaded.after;
    if (!mesh || !mesh.positions || !mesh.indices) {
        return null;
    }
    const vertexCount = mesh.positions.length / 3;
    const faceCount = mesh.indices.length / 3;
    const hasAdded = Boolean(mesh.added && mesh.added.length === faceCount);
    const lines = [
        "ply",
        "format ascii 1.0",
        "comment MeshReady viewer copy-as-text (float32)",
        `element vertex ${vertexCount}`,
        "property float x",
        "property float y",
        "property float z",
        `element face ${faceCount}`,
        "property list uchar int vertex_indices",
    ];
    if (hasAdded) {
        lines.push("property int added");
    }
    lines.push("end_header");
    for (let i = 0; i < vertexCount; i += 1) {
        lines.push(`${mesh.positions[i * 3]} ${mesh.positions[i * 3 + 1]} ${mesh.positions[i * 3 + 2]}`);
    }
    for (let f = 0; f < faceCount; f += 1) {
        const base = `3 ${mesh.indices[f * 3]} ${mesh.indices[f * 3 + 1]} ${mesh.indices[f * 3 + 2]}`;
        lines.push(hasAdded ? `${base} ${mesh.added[f] ? 1 : 0}` : base);
    }
    return lines.join("\n") + "\n";
}

async function runRepair() {
    const button = document.querySelector("#repair");
    const cancelButton = document.querySelector("#cancel-repair");
    if (button.disabled) {
        return;
    }
    if (!beforeSource) {
        setStatus("Load a mesh in Before before repairing.", true);
        return;
    }
    if (beforeSource.bytes.byteLength > MAX_MESH_BYTES) {
        setStatus("That mesh is over the 100 MB in-browser repair limit. Use the meshready command-line tool instead.", true);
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
    cancelButton.hidden = false;
    setStatus("Repairing the Before mesh in this browser…");
    const started = performance.now();
    try {
        const copy = beforeSource.bytes.slice(0);
        const weldDuplicates = document.querySelector("#weld-duplicates").checked;
        const removeFloating = document.querySelector("#remove-floating").checked;
        const fixNonManifold = document.querySelector("#fix-non-manifold").checked;
        const result = await callWorker({
            type: "repair",
            bytes: copy,
            filename,
            maxBoundaryEdges,
            weldDuplicates,
            removeFloating,
            fixNonManifold,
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
            } else {
                // The module loaded (it produced this error), so the
                // "loads on first Repair" note no longer applies.
                setRepairNote("");
            }
            return;
        }
        setRepairNote("");
        repairDownload = {
            ply: result.ply,
            report: result.reportJson,
            outputName: result.outputName || "repaired.ply",
        };
        document.querySelector("#download-bar").hidden = false;
        prepareDownloadLinks();
        const reported = showReport(result.reportJson, "report.json", { elapsedMs });
        if (result.beforeNonManifold && loaded.before) {
            showMesh("before", {
                ...loaded.before,
                nonManifold: result.beforeNonManifold,
                nonManifoldCount: result.beforeNonManifoldCount,
                nonManifoldTruncated: result.beforeNonManifoldTruncated,
            }, filename);
        }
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
        cancelButton.hidden = true;
    }
}

// The repair module is not probed or loaded on page load; the first
// Repair click creates the worker and loads it, and runRepair reports
// "In-browser repair is unavailable" in the repair note if that fails.

document.querySelector("#repair").addEventListener("click", () => {
    runRepair();
});
document.querySelector("#cancel-repair").addEventListener("click", () => {
    terminateRepairWorker();
});
document.querySelector("#copy-report").addEventListener("click", () => {
    if (!repairDownload) {
        return;
    }
    copyTextLayered(repairDownload.report, "Report");
});
document.querySelector("#copy-ply").addEventListener("click", () => {
    if (!repairDownload) {
        return;
    }
    const text = afterMeshAsAsciiPly();
    if (!text) {
        setStatus("No repaired mesh is displayed, so there is no PLY text to copy. Run Repair first.", true);
        return;
    }
    const size = new Blob([text]).size;
    if (size > 8 * 1024 * 1024) {
        setStatus(`The PLY as text would be ${formatBytes(size)}, too large to copy reliably (clipboard and paste limits). Use the download link, open it in a new tab, or run the meshready command-line tool instead.`, true);
        return;
    }
    if (size > 2 * 1024 * 1024) {
        setStatus(`Copying ${formatBytes(size)} of PLY text; large pastes can be slow or truncated by the receiving app.`);
    }
    copyTextLayered(text, "PLY");
});
document.querySelector("#open-ply").addEventListener("click", () => openInNewTab(plyBlobUrl, "repaired PLY"));
document.querySelector("#open-report").addEventListener("click", () => {
    // Small report: a data: URI tab survives some frames that block blob:.
    if (repairDownload && repairDownload.report.length < 512 * 1024) {
        const dataUrl = "data:application/json;charset=utf-8," + encodeURIComponent(repairDownload.report);
        const opened = window.open(dataUrl, "_blank", "noopener");
        if (opened) {
            setStatus("Opened report.json in a new tab. Save it from there (Ctrl+S / Cmd+S).");
            return;
        }
    }
    openInNewTab(reportBlobUrl, "report");
});
document.querySelector("#manual-copy-select").addEventListener("click", () => {
    const area = document.querySelector("#manual-copy-text");
    area.focus();
    area.select();
});
for (const id of ["#download-ply", "#download-report"]) {
    document.querySelector(id).addEventListener("click", () => {
        setStatus("Download requested. If nothing arrives in your downloads folder, the embedding frame blocked it: right-click the link and choose “Save link as…”, or use “Open in new tab” / copy instead.");
    });
}

window.__meshreadyBooted = true;
applyDisplay();
frame();
loadDemo();
