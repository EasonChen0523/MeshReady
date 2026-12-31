import * as THREE from "../vendor/three.module.js";
import { holeDiagnosisText, MAX_MESH_BYTES } from "./parse.js";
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
const verdictEl = document.querySelector("#verdict");
const diagnosisBody = document.querySelector("#diagnosis-body");
const repairButton = document.querySelector("#repair");
const afterPane = document.querySelector("#after-pane");
const compareEl = document.querySelector("#compare");
const compareSlider = document.querySelector("#compare-slider");

const display = {
    wireframe: false,
    flat: false,
    showBoundary: true,
    showAdded: true,
    showFloating: true,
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

// Icon-first diagnosis (step 2) and result (step 4): a traffic-light
// verdict badge plus a grid of icon cards -- big number, 2-3 word label,
// status colour. All explanation lives in title tooltips, not on screen.
// Numbers come from the parse worker's load-time diagnosis; after Repair
// the C++ checklist in step 4 is authoritative.
const ICON_PATHS = {
    // Ring with a gap: a hole in the surface.
    holes: '<path d="M12 3.5a8.5 8.5 0 1 0 8.5 8.5"/><path d="M15.5 4.5l5 5M20.5 4.5l-5 5"/>',
    // Closed ring: boundary loops.
    loops: '<circle cx="12" cy="12" r="8.5"/><circle cx="12" cy="12" r="1.6" fill="currentColor" stroke="none"/>',
    // Open polyline with end dots: boundary edges.
    boundary: '<path d="M4 18L9 7l5 7 6-8"/><circle cx="4" cy="18" r="1.8" fill="currentColor" stroke="none"/><circle cx="20" cy="6" r="1.8" fill="currentColor" stroke="none"/>',
    // Main piece plus a detached fragment: floating components.
    floating: '<path d="M3 17L9 6l6 11z"/><path d="M16.5 5.5l4 6.5h-8z"/>',
    // Two overlapping dots: duplicate points.
    duplicates: '<circle cx="9" cy="12" r="5.5"/><circle cx="15" cy="12" r="5.5"/>',
    // Three faces sharing one edge: non-manifold.
    nonManifold: '<path d="M12 12V3.5M12 12l7.5 6M12 12l-7.5 6"/><circle cx="12" cy="12" r="1.8" fill="currentColor" stroke="none"/>',
    // Triangle squashed onto a line: a degenerate face.
    degenerate: '<path d="M3.5 17.5l17-11"/><circle cx="3.5" cy="17.5" r="1.8" fill="currentColor" stroke="none"/><circle cx="12" cy="12" r="1.8" fill="currentColor" stroke="none"/><circle cx="20.5" cy="6.5" r="1.8" fill="currentColor" stroke="none"/>',
    // Box outline: closed shell (check/cross is the big value).
    shell: '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M4 7.5l8 4.5 8-4.5M12 12v9"/>',
    // Triangle mesh: faces.
    faces: '<path d="M12 4l8 15H4z"/><path d="M12 4v15M4 19l8-7.5L20 19"/>',
    // Dots joined by lines: vertices.
    vertices: '<path d="M6 18L12 6l6 12M6 18h12"/><circle cx="6" cy="18" r="2" fill="currentColor" stroke="none"/><circle cx="12" cy="6" r="2" fill="currentColor" stroke="none"/><circle cx="18" cy="18" r="2" fill="currentColor" stroke="none"/>',
    check: '<path d="M4.5 12.5l5 5L19.5 6.5"/>',
    cross: '<path d="M6 6l12 12M18 6L6 18"/>',
    arrow: '<path d="M4 12h15M14 6l6 6-6 6"/>',
};

function svgIcon(name, className = "") {
    const span = document.createElement("span");
    span.className = `check-icon ${className}`.trim();
    span.setAttribute("aria-hidden", "true");
    span.innerHTML = `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" ` +
        `stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">${ICON_PATHS[name]}</svg>`;
    return span;
}

function fmtCount(value) {
    return Number.isFinite(value) ? value.toLocaleString("en-US") : "—";
}

// One check = one card: icon + short label on top, big number below,
// status colour on the left edge and icon. Detail goes in the tooltip.
function checkCard({ icon, label, value, status = "info", tooltip = "", iconClass = "", wide = false }) {
    const card = document.createElement("div");
    card.className = `check-card status-${status}${wide ? " check-wide" : ""}`;
    if (tooltip) {
        card.title = tooltip;
    }
    const head = document.createElement("div");
    head.className = "check-head";
    head.appendChild(svgIcon(icon, iconClass));
    const labelEl = document.createElement("span");
    labelEl.className = "check-label";
    labelEl.textContent = label;
    head.appendChild(labelEl);
    const valueEl = document.createElement("div");
    valueEl.className = "check-value";
    if (typeof value === "string" || typeof value === "number") {
        valueEl.textContent = String(value);
    } else {
        valueEl.appendChild(value);
    }
    card.append(head, valueEl);
    return card;
}

// Big before -> after numbers for the result cards.
function beforeAfter(before, after) {
    const wrap = document.createElement("span");
    wrap.className = "before-after";
    const beforeEl = document.createElement("span");
    beforeEl.className = "ba-before";
    beforeEl.textContent = before;
    const afterEl = document.createElement("span");
    afterEl.className = "ba-after";
    afterEl.textContent = after;
    wrap.append(beforeEl, svgIcon("arrow", "ba-arrow"), afterEl);
    return wrap;
}

// Traffic-light verdict: coloured dot + one short phrase, no paragraph.
function verdictBadge(phrase, kind, tooltip = "") {
    const badge = document.createElement("span");
    badge.className = `verdict-badge verdict-${kind}`;
    if (tooltip) {
        badge.title = tooltip;
    }
    const dot = document.createElement("span");
    dot.className = "verdict-dot";
    dot.setAttribute("aria-hidden", "true");
    badge.append(dot, document.createTextNode(phrase));
    return badge;
}

function renderDiagnosis(mesh, filename) {
    const d = mesh.diagnosis;
    diagnosisBody.replaceChildren();
    verdictEl.replaceChildren();
    if (!d) {
        verdictEl.appendChild(verdictBadge("Unavailable", "bad",
            "Diagnosis unavailable for this mesh."));
        return;
    }
    // The outer boundary of each piece (the open scan edge, and the rim of
    // every floating fragment) is not a hole; the rest are. Older parse
    // results without d.holes count one open boundary.
    const holes = Number.isFinite(d.holes) ? d.holes : Math.max(d.boundaryLoops - 1, 0);
    const degenerate = d.degenerateFaces || 0;
    const problems = holes + d.floatingFragments + d.duplicateVertices + d.nonManifoldEdges + degenerate;
    if (d.closedShell) {
        verdictEl.appendChild(verdictBadge("Closed shell", "ok",
            "No holes, no floating fragments, no non-manifold edges. Nothing to repair."));
    } else if (problems === 0) {
        verdictEl.appendChild(verdictBadge("Clean", "ok",
            "No problems found; repair should change nothing. " +
            "One open boundary is normal for an intraoral scan."));
    } else {
        verdictEl.appendChild(verdictBadge("Repairable", "warn",
            "Problems found (see cards). Press Repair in step 3; " +
            "the outer boundary of each separate piece stays open."));
    }
    const grid = document.createElement("div");
    grid.className = "check-grid";
    grid.append(
        checkCard({
            icon: "holes", label: "Holes", value: fmtCount(holes),
            status: holes > 0 ? "warn" : "ok", iconClass: "icon-boundary",
            tooltip: `Boundary loops that are not the outer boundary of a piece: ${d.boundaryLoops} loops total, ` +
                `${d.outerBoundaries ?? 1} outer. The open rim of a floating fragment counts under Floating, not here. ` +
                "Small holes are filled by Repair; the outer boundary of each separate piece is kept open. " +
                "This is an estimate; the step 4 report decides.",
        }),
        checkCard({
            icon: "loops", label: "Boundary loops", value: fmtCount(d.boundaryLoops),
            status: d.boundaryLoops === 0 ? "ok" : (d.boundaryLoops === 1 ? "info" : "warn"),
            iconClass: "icon-boundary",
            tooltip: "Loops of edges used by exactly one triangle (red on the model). " +
                "One loop is the open edge of an intraoral scan and is expected.",
        }),
        checkCard({
            icon: "boundary", label: "Boundary edges", value: fmtCount(d.boundaryEdges),
            status: d.boundaryEdges === 0 ? "ok" : (holes > 0 ? "warn" : "info"),
            iconClass: "icon-boundary",
            tooltip: "Edges used by exactly one triangle (red on the model). " +
                "An open intraoral scan always has boundary edges along its true edge.",
        }),
        checkCard({
            icon: "floating", label: "Floating", value: fmtCount(d.floatingFragments),
            status: d.floatingFragments > 0 ? "warn" : "ok",
            iconClass: "icon-floating",
            tooltip: `${d.components} separate component(s) total. Every piece except the largest ` +
                "is drawn teal and listed below with its size and position. Floating fragments " +
                "(tongue, cheek, scan debris) are removed only if you enable " +
                "“Remove floating” in Advanced options.",
        }),
        checkCard({
            icon: "duplicates", label: "Duplicates exact", value: fmtCount(d.duplicateVertices),
            status: d.duplicateVertices > 0 ? "warn" : "ok",
            tooltip: `Vertices at exactly the same position (${d.duplicateGroups} group(s)). ` +
                "PLY seams duplicate points on purpose; weld only via Advanced options. " +
                "Near duplicates (within the weld epsilon) are counted only after Repair, " +
                "in the step 4 “Duplicates near” card.",
        }),
        checkCard({
            icon: "degenerate", label: "Degenerate", value: fmtCount(degenerate),
            status: degenerate > 0 ? "warn" : "ok",
            tooltip: "Faces that use the same vertex twice, so they have no area. " +
                "Repair drops them when it reads the file; they are left out of every other " +
                "count here (non-manifold, boundary, floating) and are not drawn.",
        }),
        checkCard({
            icon: "nonManifold", label: "Non-manifold", value: fmtCount(d.nonManifoldEdges),
            status: d.nonManifoldEdges > 0 ? "bad" : "ok", iconClass: "icon-non-manifold",
            tooltip: "Edges shared by three or more triangles, or two in the same " +
                "direction (pink on the model). Fix via Advanced options.",
        }),
        checkCard({
            icon: "shell", label: "Closed shell", value: d.closedShell ? "✓" : "✕",
            status: d.closedShell ? "ok" : "info",
            tooltip: d.closedShell
                ? "Watertight: no boundary loops, no non-manifold edges."
                : "Not closed. An open intraoral scan surface is expected to stay open: " +
                    "outer boundaries are kept on purpose and are not by themselves a defect.",
        }),
        checkCard({
            icon: "faces", label: "Faces · Vertices",
            value: `${fmtCount(d.faces)} · ${fmtCount(d.vertices)}`,
            status: "info", wide: true,
            tooltip: `${d.faces} triangles in the file` +
                (degenerate > 0 ? ` (${d.faces - degenerate} after dropping ${degenerate} degenerate)` : "") +
                `, ${d.vertices} vertices.`,
        }),
    );
    diagnosisBody.appendChild(grid);
    if (Array.isArray(d.fragments) && d.fragments.length > 0) {
        diagnosisBody.appendChild(pieceList({
            title: "Floating pieces",
            pieces: d.fragments,
            total: d.floatingFragments,
            truncated: d.fragmentsTruncated,
            showRim: true,
            tooltip: "Every separate piece except the largest, largest first. Size is the " +
                "bounding box in the file's units (millimetres for most intraoral scans). " +
                "Show zooms both views to the piece and outlines it in blue.",
        }));
    }
}

// Lengths in the file's units: three significant digits, no exponent for
// the sizes a dental scan has.
function fmtLength(value) {
    if (!Number.isFinite(value)) {
        return "—";
    }
    const magnitude = Math.abs(value);
    if (magnitude !== 0 && magnitude < 0.001) {
        return value.toExponential(1);
    }
    return Number(value.toPrecision(3)).toString();
}

let selectedPieceRow = null;

// Zoom both views to one listed piece and outline it. A tiny piece is
// framed with some of the surrounding scan, so you can see where it sits.
function focusPiece(piece, row, label) {
    beforeView.resize();
    afterView.resize();
    const model = unionBounds();
    const modelSize = model ? model.getSize(new THREE.Vector3()).length() : 1;
    const center = new THREE.Vector3(...piece.center);
    const pieceRadius = Math.hypot(...piece.size) * 0.5;
    const radius = Math.max(pieceRadius * 1.8, modelSize * 0.03, 1e-3);
    const fov = (beforeView.camera.fov * Math.PI) / 180;
    const distance = (radius / Math.sin(fov / 2)) * 1.2;
    const direction = beforeView.camera.position.clone()
        .sub(beforeView.controls.target).normalize();
    const position = center.clone().add(direction.multiplyScalar(distance));
    for (const view of [beforeView, afterView]) {
        view.camera.near = Math.max(distance / 400, 1e-4);
        view.camera.far = Math.max(distance * 100, modelSize * 4);
        view.place(position, center);
        view.setMarker(piece.min, piece.max, modelSize * 0.01);
    }
    if (selectedPieceRow) {
        selectedPieceRow.classList.remove("selected");
    }
    selectedPieceRow = row || null;
    if (selectedPieceRow) {
        selectedPieceRow.classList.add("selected");
    }
    requestRender();
    const count = Number.isFinite(piece.faces)
        ? `${fmtCount(piece.faces)} face(s)`
        : `${fmtCount(piece.edges)} boundary edge(s)`;
    setStatus(`Showing ${label}: ${count}, ` +
        `${piece.size.map(fmtLength).join(" × ")} in file units. Press Fit to see the whole mesh again.`);
}

function clearMarkers() {
    beforeView.setMarker(null);
    afterView.setMarker(null);
    if (selectedPieceRow) {
        selectedPieceRow.classList.remove("selected");
        selectedPieceRow = null;
    }
}

// A collapsible table of pieces (floating fragments, filled patches) with
// a Show button per row that jumps to it.
function pieceList({ title, pieces, total, truncated, showRim, showBends, tooltip, itemLabel = "piece" }) {
    const details = document.createElement("details");
    details.className = "advanced piece-list";
    details.open = true;
    const summary = document.createElement("summary");
    summary.textContent = `${title} (${fmtCount(total)})`;
    if (tooltip) {
        summary.title = tooltip;
    }
    details.appendChild(summary);
    const table = document.createElement("table");
    const head = document.createElement("tr");
    const columns = ["#", "Faces"];
    if (showRim) {
        columns.push("Rim edges");
    }
    if (showBends) {
        columns.push("Bend at rim", "Bend inside");
    }
    columns.push("Size", "Centre (x, y, z)", "");
    for (const name of columns) {
        const th = document.createElement("th");
        th.textContent = name;
        head.appendChild(th);
    }
    table.appendChild(head);
    pieces.forEach((piece, index) => {
        const row = document.createElement("tr");
        const cells = [String(index + 1), fmtCount(piece.faces)];
        if (showRim) {
            cells.push(fmtCount(piece.boundaryEdges));
        }
        if (showBends) {
            cells.push(`${Math.round(piece.rimBend)}°`, `${Math.round(piece.innerBend)}°`);
        }
        cells.push(piece.size.map(fmtLength).join(" × "),
            piece.center.map((value) => Number(value.toFixed(2)).toString()).join(", "));
        for (const text of cells) {
            const td = document.createElement("td");
            td.textContent = text;
            row.appendChild(td);
        }
        const action = document.createElement("td");
        const button = document.createElement("button");
        button.type = "button";
        button.className = "piece-show";
        button.textContent = "Show";
        button.addEventListener("click", () => focusPiece(piece, row, `${itemLabel} ${index + 1}`));
        action.appendChild(button);
        row.appendChild(action);
        table.appendChild(row);
    });
    details.appendChild(table);
    if (truncated) {
        const note = document.createElement("p");
        note.className = "meta";
        note.textContent = `Listing the ${pieces.length} largest of ${fmtCount(total)}; all are drawn.`;
        details.appendChild(note);
    }
    return details;
}

function renderPatches(mesh) {
    const body = document.querySelector("#patch-body");
    body.replaceChildren();
    const info = mesh && mesh.patches;
    if (!info || info.count === 0) {
        return;
    }
    body.appendChild(pieceList({
        title: "Filled patches",
        pieces: info.patches,
        total: info.count,
        truncated: info.truncated,
        showRim: false,
        showBends: true,
        itemLabel: "patch",
        tooltip: "Faces added by hole filling (amber, with amber dots at their corners), " +
            "grouped per filled hole, largest first. Bend at rim is the sharpest angle between " +
            "a patch face and the old face next to it; bend inside, between two patch faces " +
            "(0° flat, 180° folded back). Show zooms both views to the patch.",
    }));
}

// Reasons from the report for loops left open, by edge count. Outer
// boundaries are left out: they are kept on purpose and are not holes.
function openHoleReasons(reportData) {
    const fill = reportData && reportData.repairs && reportData.repairs.fill_small_holes;
    if (!fill || typeof fill !== "object" || !Array.isArray(fill.skipped)) {
        return null;
    }
    const reasons = new Map();
    for (const item of fill.skipped) {
        if (!item || item.reason === "boundary is the outer boundary of an open surface") {
            continue;
        }
        if (!reasons.has(item.edge_count)) {
            reasons.set(item.edge_count, []);
        }
        reasons.get(item.edge_count).push(String(item.reason));
    }
    return reasons;
}

// Holes still open in a mesh, with the reason the report gives for each,
// and a Show button per row. Edge counts are matched to the report; when
// two holes have the same count, their reasons are handed out in order.
function openHoleList(diagnosis, reportData) {
    const holes = diagnosis && Array.isArray(diagnosis.openHoles) ? diagnosis.openHoles : [];
    if (holes.length === 0) {
        return null;
    }
    const reasons = openHoleReasons(reportData);
    const details = document.createElement("details");
    details.className = "advanced piece-list";
    details.open = true;
    const summary = document.createElement("summary");
    summary.textContent = `Holes left open (${fmtCount(diagnosis.holes)})`;
    summary.title = "Loops that are not the outer boundary of their piece, most edges first. " +
        "Edges is the number of boundary edges; Reason is what the repair report says. " +
        "Show zooms both views to the hole and outlines it in blue. Turn on Problem edges " +
        "to see its red edge points.";
    details.appendChild(summary);
    const table = document.createElement("table");
    const head = document.createElement("tr");
    const columns = ["#", "Edges"];
    if (reasons) {
        columns.push("Reason");
    }
    columns.push("Size", "Centre (x, y, z)", "");
    for (const name of columns) {
        const th = document.createElement("th");
        th.textContent = name;
        head.appendChild(th);
    }
    table.appendChild(head);
    holes.forEach((hole, index) => {
        const row = document.createElement("tr");
        const cells = [String(index + 1), fmtCount(hole.edges)];
        if (reasons) {
            const left = reasons.get(hole.edges);
            cells.push(left && left.length > 0 ? left.shift() : "—");
        }
        cells.push(hole.size.map(fmtLength).join(" × "),
            hole.center.map((value) => Number(value.toFixed(2)).toString()).join(", "));
        for (const text of cells) {
            const td = document.createElement("td");
            td.textContent = text;
            row.appendChild(td);
        }
        const action = document.createElement("td");
        const button = document.createElement("button");
        button.type = "button";
        button.className = "piece-show";
        button.textContent = "Show";
        button.addEventListener("click", () => focusPiece(hole, row, `hole ${index + 1}`));
        action.appendChild(button);
        row.appendChild(action);
        table.appendChild(row);
    });
    details.appendChild(table);
    if (diagnosis.openHolesTruncated) {
        const note = document.createElement("p");
        note.className = "meta";
        note.textContent = `Listing the ${holes.length} largest of ${fmtCount(diagnosis.holes)}.`;
        details.appendChild(note);
    }
    return details;
}

function renderOpenHoles(mesh, reportJson) {
    let reportData = null;
    if (reportJson) {
        try {
            reportData = JSON.parse(reportJson);
        } catch (error) {
            reportData = null;
        }
    }
    const list = openHoleList(mesh && mesh.diagnosis, reportData);
    if (list) {
        document.querySelector("#patch-body").appendChild(list);
    }
    const strips = edgeStripList(reportData);
    if (strips) {
        document.querySelector("#patch-body").appendChild(strips);
    }
    const diagnosis = holeDiagnosisPanel(reportData);
    if (diagnosis) {
        document.querySelector("#patch-body").appendChild(diagnosis);
    }
}

// What the repair saw at each hole it tried to fill, as numbers, with a
// Copy button so the text can be pasted elsewhere. Closed by default.
function holeDiagnosisPanel(reportData) {
    const fill = reportData && reportData.repairs && reportData.repairs.fill_small_holes;
    if (!fill || typeof fill !== "object" || !Array.isArray(fill.hole_diagnosis) || fill.hole_diagnosis.length === 0) {
        return null;
    }
    const text = holeDiagnosisText(fill);
    const details = document.createElement("details");
    details.className = "advanced piece-list";
    const summary = document.createElement("summary");
    summary.textContent = `Hole diagnosis (${fmtCount(fill.hole_diagnosis.length)})`;
    summary.title = "For each hole the repair tried to fill: which patch it used, the sharpest bends, why a " +
        "smooth patch was not used, and the old faces around the rim. Numbers only; Copy puts the text on the clipboard.";
    details.appendChild(summary);
    const button = document.createElement("button");
    button.type = "button";
    button.className = "piece-show";
    button.textContent = "Copy";
    button.addEventListener("click", () => copyTextLayered(text, "Hole diagnosis"));
    details.appendChild(button);
    const pre = document.createElement("pre");
    pre.className = "meta";
    pre.style.whiteSpace = "pre-wrap";
    pre.textContent = text;
    details.appendChild(pre);
    return details;
}

// Thin strips at the outer edge that the repair removed so a hole it could
// not fill joins the outer edge. They are gone from After, so Show outlines
// where they were; Before still shows them.
function edgeStripList(reportData) {
    const fill = reportData && reportData.repairs && reportData.repairs.fill_small_holes;
    if (!fill || typeof fill !== "object" || !Array.isArray(fill.edge_strips)) {
        return null;
    }
    const pieces = [];
    for (const item of fill.edge_strips) {
        if (!item || !Array.isArray(item.min) || !Array.isArray(item.max) ||
            item.min.length !== 3 || item.max.length !== 3) {
            continue;
        }
        const min = item.min.map(Number);
        const max = item.max.map(Number);
        if (![...min, ...max].every(Number.isFinite)) {
            continue;
        }
        pieces.push({
            faces: Number(item.faces),
            min,
            max,
            size: max.map((value, axis) => value - min[axis]),
            center: max.map((value, axis) => (value + min[axis]) / 2),
        });
    }
    if (pieces.length === 0) {
        return null;
    }
    return pieceList({
        title: "Edge strips removed",
        pieces,
        total: pieces.length,
        truncated: false,
        showRim: false,
        itemLabel: "edge strip",
        tooltip: "Thin strips of faces between a hole that could not be filled and the outer " +
            "edge. They were removed so the hole joins the outer edge. Show outlines where each " +
            "strip was; Before still shows it.",
    });
}

// Before/after wipe: the After pane is stacked over Before and clipped
// from the right by the slider, so dragging right reveals more After
// (slider at Before = all Before, at After = all After).
// Both canvases are the same size and the cameras are linked, so the two
// meshes line up exactly.
function applyCompare() {
    const value = Number(compareSlider.value);
    afterPane.style.clipPath = `inset(0 ${100 - value}% 0 0)`;
    requestRender();
}

function setCompareVisible(visible) {
    document.querySelector("#stage").classList.toggle("compare-on", visible);
    afterPane.hidden = !visible;
    compareEl.hidden = !visible;
    if (visible) {
        compareSlider.value = "50";
        applyCompare();
    }
    requestRender();
}

// A new Before mesh invalidates the old result: clear After, downloads,
// and the report so step 4 never shows a stale repair.
function clearResult() {
    loaded.after = null;
    repairDownload = null;
    setCompareVisible(false);
    document.querySelector("#download-bar").hidden = true;
    document.querySelector("#result-empty").hidden = false;
    document.querySelector("#after-meta").textContent = "";
    reportBody.replaceChildren();
    document.querySelector("#patch-body").replaceChildren();
    clearMarkers();
    refreshHint();
}

function showMesh(slot, mesh, filename) {
    loaded[slot] = mesh;
    views[slot].setMesh({
        positions: mesh.positions,
        indices: mesh.indices,
        added: mesh.added,
        floating: mesh.diagnosis ? mesh.diagnosis.fragmentMask : null,
        boundary: mesh.boundary,
        nonManifold: mesh.nonManifold,
    });
    const metaEl = document.querySelector(`#${slot}-meta`);
    metaEl.textContent = filename;
    metaEl.title = meshSummary(mesh, filename);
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
        setStatus("That is a report, not a mesh. Load it under Advanced options, or drop an STL/PLY mesh.", true);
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
        if (slot === "before") {
            document.body.classList.add("loaded");
            clearResult();
            renderDiagnosis(parsed, name);
            repairButton.disabled = false;
            setStatus(`Loaded ${name}. Diagnosis is in step 2; press Repair when ready.`);
        } else {
            setCompareVisible(true);
            renderPatches(parsed);
            renderOpenHoles(parsed, null);
            setStatus(`Loaded ${name} as the After mesh. Drag the slider to compare.`);
        }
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


// Step 4 result: same icon cards as step 2, big before -> after numbers.
// Status judges the After side. Boundary rows are the exception: an
// intraoral scan is an open surface, so a remaining boundary is expected
// (outer boundaries are kept) and stays neutral, not a failure.
// Explanation lives in tooltips; the full report detail is collapsed
// under "Details" in showReport.
function resultStatus(key, afterValue, data) {
    if (!Number.isFinite(afterValue)) {
        return "info";
    }
    switch (key) {
    case "holes":
        return afterValue === 0 ? "ok" : "warn";
    case "floating":
    case "exact_duplicate_vertices":
    case "near_duplicate_vertices":
        return afterValue === 0 ? "ok" : "warn";
    case "non_manifold_edges":
        return afterValue === 0 ? "ok" : "bad";
    case "boundary_loops":
    case "boundary_edges": {
        if (afterValue === 0) {
            return "ok";
        }
        const fill = data.repairs && data.repairs.fill_small_holes;
        if (fill && typeof fill === "object" &&
            (Number.isFinite(fill.outer_boundaries_kept)
                ? fill.outer_boundaries_kept > 0 : fill.largest_boundary_preserved)) {
            return "info";
        }
        return "warn";
    }
    default:
        return "info";
    }
}

// "ok", "large" or "too_large"; reports from before the check have none.
function epsilonCheck(data) {
    const diagnosis = data && data.diagnosis && data.diagnosis.duplicate_points;
    return (diagnosis && diagnosis.epsilon_check) || "ok";
}

function epsilonWarning(reportJson) {
    const data = JSON.parse(reportJson);
    if (epsilonCheck(data) === "ok") {
        return "";
    }
    const { epsilon, median_edge_length: median } = data.diagnosis.duplicate_points;
    return ` Note: the weld epsilon (${epsilon}) is large next to the median edge length ` +
        `(${Number(median.toPrecision(3))}), so near duplicates can be ordinary neighboring points. ` +
        "Check the unit of the file, or lower the epsilon in Advanced options.";
}

function duplicateCount(side, key) {
    const duplicates = side && side.duplicate_points;
    return duplicates && Number.isFinite(duplicates[key]) ? duplicates[key] : NaN;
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
    const closedTooltip = closed
        ? "Closed shell: no boundary loops and no non-manifold edges."
        : "Not a closed shell. An open intraoral scan surface is expected to stay open: " +
            "outer boundaries are kept on purpose and are not by themselves a defect.";
    if (!checklist || !checklist.before || !checklist.after) {
        // Old report without a checklist: verdict + closed-shell card only.
        const badgeRow = document.createElement("p");
        badgeRow.className = "verdict";
        badgeRow.appendChild(verdictBadge(closed ? "Closed shell" : "Open scan",
            closed ? "ok" : "info", closedTooltip));
        const grid = document.createElement("div");
        grid.className = "check-grid";
        grid.appendChild(checkCard({
            icon: "shell", label: "Closed shell", value: closed ? "✓" : "✕",
            status: closed ? "ok" : "info", tooltip: closedTooltip, wide: true,
        }));
        wrap.append(badgeRow, grid);
        return wrap;
    }
    const before = checklist.before;
    // Loops that are not the outer boundary of a piece. Reports written
    // before outer_boundaries_kept existed count one open boundary.
    const fillReport = data.repairs && data.repairs.fill_small_holes;
    const outerKept = fillReport && Number.isFinite(fillReport.outer_boundaries_kept)
        ? fillReport.outer_boundaries_kept : 1;
    const holesOf = (side) => Math.max((side.boundary_loops || 0) - outerKept, 0);
    // With an epsilon too large for the mesh, near duplicates are ordinary
    // neighbors and not a problem that is left.
    const nearIsReliable = epsilonCheck(data) !== "too_large";
    // What is left, by kind, so a "Partly repaired" badge says why (for
    // example floating fragments left on purpose while holes are all filled).
    const left = [
        [holesOf(after), "hole", "holes"],
        [Math.max((after.components || 1) - 1, 0), "floating piece", "floating pieces"],
        [duplicateCount(after, "exact_duplicate_vertices") || 0, "exact duplicate", "exact duplicates"],
        [nearIsReliable ? duplicateCount(after, "near_duplicate_vertices") || 0 : 0,
            "near duplicate", "near duplicates"],
        [after.non_manifold_edges || 0, "non-manifold edge", "non-manifold edges"],
    ].filter(([count]) => count > 0);
    const remaining = left.reduce((sum, [count]) => sum + count, 0);
    const leftText = left
        .map(([count, one, many]) => `${fmtCount(count)} ${count === 1 ? one : many}`)
        .join(", ");
    // Degenerate faces dropped when the file was read. The report count
    // also includes faces a weld collapsed, which it reports on its own.
    const welded = data.repairs && typeof data.repairs.weld_duplicate_points === "object"
        ? data.repairs.weld_duplicate_points : null;
    const degenerateDropped = Math.max((Number(data.degenerate_faces_skipped) || 0) -
        (welded && Number.isFinite(welded.faces_removed) ? welded.faces_removed : 0), 0);
    const badgeRow = document.createElement("p");
    badgeRow.className = "verdict";
    if (closed) {
        badgeRow.appendChild(verdictBadge("Closed shell", "ok", closedTooltip));
    } else if (remaining === 0) {
        badgeRow.appendChild(verdictBadge("Repaired", "ok",
            "All counted problems are gone. The open scan boundary stays open on purpose."));
    } else {
        badgeRow.appendChild(verdictBadge(`Partly repaired · left: ${leftText}`, "warn",
            "Some problems remain (amber/red cards). Advanced options in step 3 " +
            "cover floating fragments, duplicates, and non-manifold edges."));
    }
    wrap.appendChild(badgeRow);

    const grid = document.createElement("div");
    grid.className = "check-grid";
    const ba = (b, a) => beforeAfter(fmtCount(b), fmtCount(a));
    grid.append(
        checkCard({
            icon: "holes", label: "Holes", value: ba(holesOf(before), holesOf(after)),
            status: resultStatus("holes", holesOf(after), data), iconClass: "icon-boundary",
            tooltip: "Boundary loops beyond the open scan boundary, before -> after.",
        }),
        checkCard({
            icon: "loops", label: "Boundary loops",
            value: ba(before.boundary_loops, after.boundary_loops),
            status: resultStatus("boundary_loops", after.boundary_loops, data),
            iconClass: "icon-boundary",
            tooltip: "The outer boundary of each separate piece is kept open on purpose.",
        }),
        checkCard({
            icon: "boundary", label: "Boundary edges",
            value: ba(before.boundary_edges, after.boundary_edges),
            status: resultStatus("boundary_edges", after.boundary_edges, data),
            iconClass: "icon-boundary",
            tooltip: "Edges used by exactly one triangle (red), before -> after.",
        }),
        checkCard({
            icon: "floating", label: "Floating",
            value: ba(Math.max((before.components || 1) - 1, 0),
                Math.max((after.components || 1) - 1, 0)),
            status: resultStatus("floating", Math.max((after.components || 1) - 1, 0), data),
            tooltip: `Separate components: ${before.components} -> ${after.components}. ` +
                "Floating fragments are removed only with “Remove floating” enabled.",
        }),
        checkCard({
            icon: "duplicates", label: "Duplicates exact",
            value: ba(duplicateCount(before, "exact_duplicate_vertices"),
                duplicateCount(after, "exact_duplicate_vertices")),
            status: resultStatus("exact_duplicate_vertices",
                duplicateCount(after, "exact_duplicate_vertices"), data),
            tooltip: "Vertices at exactly the same position, before -> after. " +
                "PLY seams duplicate points on purpose.",
        }),
        checkCard({
            icon: "duplicates", label: "Duplicates near",
            value: ba(duplicateCount(before, "near_duplicate_vertices"),
                duplicateCount(after, "near_duplicate_vertices")),
            status: nearIsReliable ? resultStatus("near_duplicate_vertices",
                duplicateCount(after, "near_duplicate_vertices"), data) : "info",
            tooltip: nearIsReliable
                ? "Extra vertices a weld at the report epsilon would merge, before -> after."
                : "Not meaningful: the epsilon is too large for this mesh, so this counts ordinary neighbors.",
        }),
        checkCard({
            icon: "nonManifold", label: "Non-manifold",
            value: ba(before.non_manifold_edges, after.non_manifold_edges),
            status: resultStatus("non_manifold_edges", after.non_manifold_edges, data),
            iconClass: "icon-non-manifold",
            tooltip: "Edges shared by 3+ triangles or two in the same direction (pink), before -> after.",
        }),
        checkCard({
            icon: "shell", label: "Closed shell",
            value: beforeAfter(before.closed_shell ? "✓" : "✕", closed ? "✓" : "✕"),
            status: closed ? "ok" : "info", tooltip: closedTooltip,
        }),
        checkCard({
            icon: "degenerate", label: "Degenerate removed",
            value: fmtCount(degenerateDropped), status: "info",
            tooltip: "Faces in the file that use the same vertex twice (no area). " +
                "They are dropped when the file is read, before any repair.",
        }),
        checkCard({
            icon: "faces", label: "Faces",
            value: ba(before.faces + degenerateDropped, after.faces), status: "info",
            tooltip: "Triangle count, before -> after. Before is the file's count, the same " +
                "number step 2 shows" + (degenerateDropped > 0
                ? `; ${fmtCount(degenerateDropped)} degenerate face(s) of it were dropped on read`
                : "") + ". Hole filling adds faces (amber).",
        }),
        checkCard({
            icon: "vertices", label: "Vertices",
            value: ba(before.vertices, after.vertices), status: "info",
            tooltip: "Vertex count, before -> after.",
        }),
    );
    wrap.appendChild(grid);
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
            ["epsilon_check", "Epsilon check"],
            ["median_edge_length", "Median edge length"],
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
                ["rim_spike_faces_removed", "Rim spikes removed"],
                ["rim_flaps_removed", "Rim flaps removed"],
                ["rim_flap_faces_removed", "Rim flap faces removed"],
                ["rim_folds_removed", "Folded rims trimmed"],
                ["rim_fold_faces_removed", "Folded rim faces removed"],
                ["edge_strips_removed", "Edge strips removed"],
                ["edge_strip_faces_removed", "Edge strip faces removed"],
                ["vertices_added", "Vertices added"],
                ["outer_boundaries_kept", "Outer boundaries kept"],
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
                if (welded.duplicate_faces_removed !== undefined) {
                    addRow(list, "Duplicate faces removed", String(welded.duplicate_faces_removed));
                }
                if (welded.opposite_face_pairs_kept !== undefined) {
                    addRow(list, "Opposite-facing pairs kept", String(welded.opposite_face_pairs_kept));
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
    const details = document.createElement("details");
    details.className = "advanced report-details";
    const summary = document.createElement("summary");
    summary.textContent = "Details";
    details.append(summary, list);
    reportBody.appendChild(details);
    document.querySelector("#result-empty").hidden = true;
    if (!(extras && Number.isFinite(extras.elapsedMs))) {
        setStatus(`Loaded report ${filename}.`);
    }
    return true;
}

async function loadReportFile(file) {
    const name = file.name || "report.json";
    if (!name.toLowerCase().endsWith(".json") && file.type && !file.type.includes("json")) {
        setStatus("Drop an STL or PLY mesh on the drop zone in step 1.", true);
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
    const aspect = afterPane.hidden
        ? (beforeView.camera.aspect || 1)
        : Math.min(beforeView.camera.aspect || 1, afterView.camera.aspect || 1);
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

bindDrop(document.querySelector("#drop-zone"), (file) => loadMeshFile("before", file));
bindDrop(document.querySelector("#stage"), (file) => loadMeshFile("before", file));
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
document.querySelector("#floating").addEventListener("change", (event) => {
    display.showFloating = event.target.checked;
    applyDisplay();
});
document.querySelector("#fit").addEventListener("click", () => {
    clearMarkers();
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
compareSlider.addEventListener("input", applyCompare);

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
        const beforeBuffer = await fetchBuffer("demo/before.ply");
        const before = await parseMeshInWorker(beforeBuffer, "before.ply");
        beforeSource = { bytes: beforeBuffer, filename: "before.ply" };
        beforeGeneration += 1;
        showMesh("before", before, "before.ply");
        document.body.classList.add("loaded");
        clearResult();
        renderDiagnosis(before, "before.ply");
        repairButton.disabled = false;
        fit();
        setStatus("Demo loaded: a synthetic patch with two small holes, not a scan. Press Repair in step 3.");
        requestAnimationFrame(() => {
            beforeView.render();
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

function readWeldEpsilon() {
    // A number input reports text it cannot parse as "".
    const value = document.querySelector("#weld-epsilon").value.trim();
    const parsed = Number(value);
    if (value === "" || !Number.isFinite(parsed) || parsed < 0) {
        throw new Error("Weld epsilon must be a number, 0 or greater.");
    }
    return parsed;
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
    document.querySelector("#download-help").open = true;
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
        setStatus("Load a mesh in step 1 before repairing.", true);
        return;
    }
    if (beforeSource.bytes.byteLength > MAX_MESH_BYTES) {
        setStatus("That mesh is over the 100 MB in-browser repair limit. Use the meshready command-line tool instead.", true);
        return;
    }
    let maxBoundaryEdges;
    let weldEpsilon;
    try {
        maxBoundaryEdges = readMaxEdges();
        weldEpsilon = readWeldEpsilon();
    } catch (error) {
        setStatus(error.message, true);
        return;
    }
    const generation = beforeGeneration;
    const filename = beforeSource.filename;
    button.disabled = true;
    button.textContent = "Repairing…";
    cancelButton.hidden = false;
    setStatus("Repairing in this browser…");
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
            weldEpsilon,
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
        document.querySelector("#result-empty").hidden = true;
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
            renderPatches(result.mesh);
            renderOpenHoles(result.mesh, result.reportJson);
            setCompareVisible(true);
            fit();
        }
        const ms = Math.round(elapsedMs);
        if (result.displayError) {
            setStatus(`Repaired in ${ms} ms, but the result could not be shown. ${result.displayError}`, true);
        } else if (reported) {
            setStatus(`Repaired ${filename} in ${ms} ms. Drag the slider to compare; downloads are in step 4.${epsilonWarning(result.reportJson)}`);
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
