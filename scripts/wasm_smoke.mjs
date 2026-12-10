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

function triangleStl() {
    const bytes = new Uint8Array(84 + 50);
    const view = new DataView(bytes.buffer);
    view.setUint32(80, 1, true);
    const coordinates = [0, 0, 0, 1, 0, 0, 0, 1, 0];
    let offset = 84 + 12;
    for (const value of coordinates) {
        view.setFloat32(offset, value, true);
        offset += 4;
    }
    return bytes;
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

function repair(bytes, filename, maxBoundaryEdges) {
    const result = ready.repairMesh(bytes, filename, maxBoundaryEdges);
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
assert(report.repairs.remove_small_components === "stub", "component removal is not a stub");
assert(report.repairs.fix_non_manifold === "stub", "non-manifold repair is not a stub");
const flags = addedFlags(filled.ply);
assert(flags.length === 60, `flag count ${flags.length}`);
assert(flags.slice(0, 57).every((flag) => flag === 0), "input faces were marked added");
assert(flags.slice(57).every((flag) => flag === 1), "new faces were not marked added");

const untouched = repair(before, "before.ply", 0);
assert(untouched.ok, untouched.error || "threshold 0 failed");
const untouchedReport = JSON.parse(untouched.reportJson);
assert(untouchedReport.repairs.fill_small_holes.holes_filled === 0, "threshold 0 filled a hole");
assert(untouchedReport.faces === 57, `threshold 0 faces ${untouchedReport.faces}`);
assert(untouchedReport.boundary_loops === 3, `threshold 0 loops ${untouchedReport.boundary_loops}`);

const triangle = repair(triangleStl(), "triangle.stl", 32);
assert(triangle.ok, triangle.error || "triangle repair failed");
const triangleReport = JSON.parse(triangle.reportJson);
assert(triangleReport.input_format === "stl_binary", triangleReport.input_format);
assert(triangleReport.vertices === 3, `triangle vertices ${triangleReport.vertices}`);
assert(triangleReport.faces === 2, `triangle faces ${triangleReport.faces}`);
assert(triangleReport.boundary_loops === 0, `triangle loops ${triangleReport.boundary_loops}`);
assert(triangleReport.repairs.fill_small_holes.holes_filled === 1, "triangle hole was not filled");
const triangleFlags = addedFlags(triangle.ply);
assert(triangleFlags.length === 2 && triangleFlags[0] === 0 && triangleFlags[1] === 1, "triangle added flags");

const garbage = repair(new Uint8Array([1, 2, 3, 4]), "bad.stl", 32);
assert(garbage.ok === false && typeof garbage.error === "string" && garbage.error.length > 0, "bad STL was accepted");
const wrongType = repair(new Uint8Array([1, 2, 3, 4]), "mesh.obj", 32);
assert(wrongType.ok === false, "a .obj name was accepted");

console.log("wasm smoke ok");
console.log(`demo holes_filled=${fill.holes_filled} faces_added=${fill.faces_added} ply_bytes=${filled.ply.length}`);
