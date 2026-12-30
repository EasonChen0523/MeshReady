// STL and PLY parsing for the viewer.
//
// STL corners that share an exact position are welded, matching the CLI.
// PLY indices are kept as stored. An integer per-face property named `added`
// is returned when the file has one; other extra properties are skipped.

// Largest mesh file the viewer and the WebAssembly entry point accept
// without asking first. The same 100 MB limit is enforced in
// wasm/meshready_wasm.cpp so the two sides cannot drift apart.
export const MAX_MESH_BYTES = 100 * 1024 * 1024;

const FLOAT_TOKEN = /^[-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?$/;
const INT_TOKEN = /^[-+]?\d+$/;

const SCALAR_TYPES = {
    char: { size: 1, kind: "int", signed: true },
    int8: { size: 1, kind: "int", signed: true },
    uchar: { size: 1, kind: "int", signed: false },
    uint8: { size: 1, kind: "int", signed: false },
    short: { size: 2, kind: "int", signed: true },
    int16: { size: 2, kind: "int", signed: true },
    ushort: { size: 2, kind: "int", signed: false },
    uint16: { size: 2, kind: "int", signed: false },
    int: { size: 4, kind: "int", signed: true },
    int32: { size: 4, kind: "int", signed: true },
    uint: { size: 4, kind: "int", signed: false },
    uint32: { size: 4, kind: "int", signed: false },
    float: { size: 4, kind: "float", signed: true },
    float32: { size: 4, kind: "float", signed: true },
    double: { size: 8, kind: "double", signed: true },
    float64: { size: 8, kind: "double", signed: true },
};

function extensionOf(name) {
    const dot = name.lastIndexOf(".");
    return dot < 0 ? "" : name.slice(dot + 1).toLowerCase();
}

function asBytes(buffer) {
    if (buffer instanceof Uint8Array) {
        return buffer;
    }
    return new Uint8Array(buffer);
}

function plyError(message) {
    throw new Error(`PLY: ${message}`);
}

function stlError(message) {
    throw new Error(`STL: ${message}`);
}

function finiteCoordinate(value, what) {
    if (!Number.isFinite(value) || Math.abs(value) > 3.4e38) {
        throw new Error(`${what} is not a finite coordinate`);
    }
    return value;
}

// +0 and -0 compare equal in the CLI, so they share a weld key.
function weldKey(x, y, z) {
    const buffer = new ArrayBuffer(24);
    const view = new DataView(buffer);
    view.setFloat64(0, x === 0 ? 0 : x, true);
    view.setFloat64(8, y === 0 ? 0 : y, true);
    view.setFloat64(16, z === 0 ? 0 : z, true);
    let key = "";
    for (let index = 0; index < 24; index += 1) {
        key += view.getUint8(index).toString(16).padStart(2, "0");
    }
    return key;
}

function weldTriangles(corners) {
    const map = new Map();
    const coords = [];
    const indices = [];
    for (let index = 0; index < corners.length; index += 1) {
        const point = corners[index];
        const key = weldKey(point.x, point.y, point.z);
        let vertex = map.get(key);
        if (vertex === undefined) {
            vertex = coords.length / 3;
            map.set(key, vertex);
            coords.push(point.x, point.y, point.z);
        }
        indices.push(vertex);
    }
    const positions = new Float32Array(coords);
    for (let index = 0; index < positions.length; index += 1) {
        if (!Number.isFinite(positions[index])) {
            throw new Error("coordinate does not fit in a WebGL buffer");
        }
    }
    return {
        positions,
        indices: new Uint32Array(indices),
    };
}

function packIndexed(vertices, faces, added) {
    const coords = [];
    for (const vertex of vertices) {
        finiteCoordinate(vertex.x, "vertex");
        finiteCoordinate(vertex.y, "vertex");
        finiteCoordinate(vertex.z, "vertex");
        coords.push(vertex.x, vertex.y, vertex.z);
    }
    const positions = new Float32Array(coords);
    for (let index = 0; index < positions.length; index += 1) {
        if (!Number.isFinite(positions[index])) {
            throw new Error("coordinate does not fit in a WebGL buffer");
        }
    }
    return {
        positions,
        indices: new Uint32Array(faces),
        added,
    };
}

function looksLikePly(bytes) {
    let index = 0;
    if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
        index = 3;
    }
    while (index < bytes.length && bytes[index] <= 32) {
        index += 1;
    }
    return index + 3 <= bytes.length &&
        bytes[index] === 0x70 && bytes[index + 1] === 0x6c && bytes[index + 2] === 0x79;
}

export function parseMesh(buffer, filename = "") {
    const bytes = asBytes(buffer);
    if (bytes.length === 0) {
        throw new Error("The file is empty.");
    }
    const extension = extensionOf(filename);
    if (extension === "ply" || (extension !== "stl" && looksLikePly(bytes))) {
        return parsePly(bytes);
    }
    if (extension === "stl" || extension === "") {
        return parseStl(bytes);
    }
    throw new Error("Choose an STL or PLY file.");
}

function parseHeader(bytes) {
    let cursor = 0;
    if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
        cursor = 3;
    }
    const decoder = new TextDecoder("utf-8");
    let encoding = null;
    const elements = [];
    let current = null;
    let sawPly = false;
    while (cursor < bytes.length) {
        let end = cursor;
        while (end < bytes.length && bytes[end] !== 0x0a) {
            end += 1;
        }
        const line = decoder.decode(bytes.subarray(cursor, end)).replace(/\r$/, "").trim();
        cursor = end < bytes.length ? end + 1 : end;
        if (!line) {
            continue;
        }
        const tokens = line.split(/\s+/);
        if (tokens[0] === "comment" || tokens[0] === "obj_info") {
            continue;
        }
        if (!sawPly) {
            if (tokens[0] !== "ply") {
                plyError("expected a ply header");
            }
            sawPly = true;
            continue;
        }
        if (tokens[0] === "format") {
            if (tokens[1] === "ascii") {
                encoding = "ascii";
            } else if (tokens[1] === "binary_little_endian") {
                encoding = "binary";
            } else if (tokens[1] === "binary_big_endian") {
                plyError("binary_big_endian is not supported");
            } else {
                plyError(`unknown format '${tokens[1] || ""}'`);
            }
            continue;
        }
        if (tokens[0] === "element") {
            if (tokens.length !== 3 || !INT_TOKEN.test(tokens[2]) || tokens[2][0] === "-") {
                plyError("malformed element line");
            }
            const count = Number(tokens[2]);
            if (!Number.isSafeInteger(count)) {
                plyError("element count is out of range");
            }
            current = { name: tokens[1], count, properties: [] };
            elements.push(current);
            continue;
        }
        if (tokens[0] === "property") {
            if (!current) {
                plyError("property line before element");
            }
            current.properties.push(parseProperty(tokens));
            continue;
        }
        if (tokens[0] === "end_header") {
            if (!encoding) {
                plyError("missing format");
            }
            return { encoding, elements, dataOffset: cursor };
        }
        plyError(`unexpected header line '${tokens[0]}'`);
    }
    plyError("missing end_header");
}

function parseProperty(tokens) {
    if (tokens[1] === "list") {
        if (tokens.length !== 5) {
            plyError("malformed list property");
        }
        const countType = SCALAR_TYPES[tokens[2]];
        const valueType = SCALAR_TYPES[tokens[3]];
        if (!countType || countType.kind !== "int" || !valueType) {
            plyError("unsupported list property type");
        }
        return {
            name: tokens[4],
            list: true,
            countType,
            valueType,
        };
    }
    if (tokens.length !== 3) {
        plyError("malformed property");
    }
    const valueType = SCALAR_TYPES[tokens[1]];
    if (!valueType) {
        plyError(`unsupported property type '${tokens[1]}'`);
    }
    return { name: tokens[2], list: false, valueType };
}

function vertexAndFace(elements) {
    let vertex = null;
    let face = null;
    for (const element of elements) {
        if (element.name === "vertex") {
            if (vertex || face) {
                plyError(vertex ? "duplicate vertex element" : "vertex element must come before face");
            }
            vertex = element;
        } else if (element.name === "face") {
            if (face) {
                plyError("duplicate face element");
            }
            face = element;
        } else {
            plyError(`unsupported element '${element.name}'`);
        }
    }
    if (!vertex || !face) {
        plyError("file must contain vertex and face elements");
    }
    if (vertex.properties.some((property) => property.list)) {
        plyError("list properties on vertices are not supported");
    }
    const names = new Set(vertex.properties.map((property) => property.name));
    if (!names.has("x") || !names.has("y") || !names.has("z")) {
        plyError("vertex element must have x, y, and z properties");
    }
    // A repeated coordinate would silently overwrite the earlier value
    // while reading, so reject it instead of guessing which one wins.
    for (const axis of ["x", "y", "z"]) {
        const count = vertex.properties.filter((property) => property.name === axis).length;
        if (count > 1) {
            plyError(`duplicate vertex property '${axis}'`);
        }
    }
    return { vertex, face };
}

function indexProperty(face) {
    let named = -1;
    let lists = 0;
    let only = -1;
    face.properties.forEach((property, index) => {
        if (!property.list) {
            return;
        }
        lists += 1;
        only = index;
        if (property.name === "vertex_indices" || property.name === "vertex_index") {
            named = index;
        }
    });
    if (named >= 0) {
        return named;
    }
    if (lists === 1) {
        return only;
    }
    plyError("face element has no vertex index list");
}

function addedProperty(face) {
    for (let index = 0; index < face.properties.length; index += 1) {
        const property = face.properties[index];
        if (!property.list && property.name === "added" && property.valueType.kind === "int") {
            return index;
        }
    }
    return -1;
}

function storeAdded(flags, value, faceIndex) {
    if (!Number.isFinite(value) || value < 0 || value > 255 || !Number.isInteger(value)) {
        plyError(`face ${faceIndex} added property is out of range`);
    }
    flags.push(value);
}

function parsePly(bytes) {
    const header = parseHeader(bytes);
    if (header.encoding === "ascii") {
        return parsePlyAscii(bytes, header);
    }
    return parsePlyBinary(bytes, header);
}

function asciiTokens(bytes, offset) {
    const text = new TextDecoder("utf-8").decode(bytes.subarray(offset));
    return text.trim().length === 0 ? [] : text.trim().split(/\s+/);
}

function takeToken(tokens, cursor, what) {
    if (cursor.index >= tokens.length) {
        plyError(`ASCII file ended while reading ${what}`);
    }
    const token = tokens[cursor.index];
    cursor.index += 1;
    return token;
}

function takeNumber(tokens, cursor, what) {
    const token = takeToken(tokens, cursor, what);
    if (!FLOAT_TOKEN.test(token)) {
        plyError(`invalid number '${token}' for ${what}`);
    }
    return finiteCoordinate(Number(token), what);
}

function takeInt(tokens, cursor, what) {
    const token = takeToken(tokens, cursor, what);
    if (!INT_TOKEN.test(token)) {
        plyError(`invalid integer '${token}' for ${what}`);
    }
    const value = Number(token);
    if (!Number.isSafeInteger(value)) {
        plyError(`invalid integer '${token}' for ${what}`);
    }
    return value;
}

function parsePlyAscii(bytes, header) {
    const { vertex, face } = vertexAndFace(header.elements);
    const indexOf = indexProperty(face);
    const addedOf = addedProperty(face);
    const tokens = asciiTokens(bytes, header.dataOffset);
    const cursor = { index: 0 };
    const vertices = [];
    for (let index = 0; index < vertex.count; index += 1) {
        const position = { x: 0, y: 0, z: 0 };
        let gotX = false;
        let gotY = false;
        let gotZ = false;
        for (const property of vertex.properties) {
            const what = `vertex ${index}`;
            if (property.name === "x") {
                position.x = takeNumber(tokens, cursor, what);
                gotX = true;
            } else if (property.name === "y") {
                position.y = takeNumber(tokens, cursor, what);
                gotY = true;
            } else if (property.name === "z") {
                position.z = takeNumber(tokens, cursor, what);
                gotZ = true;
            } else if (property.valueType.kind === "int") {
                takeInt(tokens, cursor, what);
            } else {
                takeNumber(tokens, cursor, what);
            }
        }
        if (!gotX || !gotY || !gotZ) {
            plyError("vertex is missing x, y, or z");
        }
        vertices.push(position);
    }

    const faces = [];
    const added = addedOf >= 0 ? [] : null;
    for (let faceIndex = 0; faceIndex < face.count; faceIndex += 1) {
        const triangle = [0, 0, 0];
        for (let propertyIndex = 0; propertyIndex < face.properties.length; propertyIndex += 1) {
            const property = face.properties[propertyIndex];
            const what = `face ${faceIndex}`;
            if (!property.list) {
                if (propertyIndex === addedOf) {
                    storeAdded(added, takeInt(tokens, cursor, `${what} added`), faceIndex);
                } else if (property.valueType.kind === "int") {
                    takeInt(tokens, cursor, what);
                } else {
                    takeNumber(tokens, cursor, what);
                }
                continue;
            }
            const count = takeInt(tokens, cursor, `${what} list count`);
            if (count < 0 || count > 1000000) {
                plyError("face vertex list is too long");
            }
            if (propertyIndex === indexOf) {
                if (count !== 3) {
                    plyError(`only triangle faces are supported (face ${faceIndex} has ${count} vertices)`);
                }
                if (property.valueType.kind !== "int") {
                    plyError("face vertex indices must be an integer type");
                }
                for (let corner = 0; corner < 3; corner += 1) {
                    const index = takeInt(tokens, cursor, what);
                    if (index < 0 || index >= vertices.length) {
                        plyError(`face ${faceIndex} references out-of-range vertex ${index}`);
                    }
                    triangle[corner] = index;
                }
            } else {
                for (let skip = 0; skip < count; skip += 1) {
                    if (property.valueType.kind === "int") {
                        takeInt(tokens, cursor, what);
                    } else {
                        takeNumber(tokens, cursor, what);
                    }
                }
            }
        }
        faces.push(triangle[0], triangle[1], triangle[2]);
    }
    if (cursor.index < tokens.length) {
        plyError(`unexpected extra data after the declared elements (${tokens.length - cursor.index} extra tokens)`);
    }
    const packed = packIndexed(vertices, faces, added ? new Uint8Array(added) : null);
    packed.formatLabel = "PLY ASCII";
    return packed;
}

function parsePlyBinary(bytes, header) {
    const { vertex, face } = vertexAndFace(header.elements);
    const indexOf = indexProperty(face);
    const addedOf = addedProperty(face);
    const indexList = face.properties[indexOf];
    if (indexList.valueType.kind !== "int") {
        plyError("face vertex indices must be an integer type");
    }
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let offset = header.dataOffset;

    function need(count) {
        if (offset + count > bytes.length) {
            plyError("binary file is truncated");
        }
    }

    function readScalar(type) {
        need(type.size);
        let value = 0;
        if (type.kind === "float") {
            value = view.getFloat32(offset, true);
        } else if (type.kind === "double") {
            value = view.getFloat64(offset, true);
        } else if (type.size === 1) {
            value = type.signed ? view.getInt8(offset) : view.getUint8(offset);
        } else if (type.size === 2) {
            value = type.signed ? view.getInt16(offset, true) : view.getUint16(offset, true);
        } else if (type.size === 4) {
            value = type.signed ? view.getInt32(offset, true) : view.getUint32(offset, true);
        } else {
            plyError("integer wider than 32 bits is not supported");
        }
        offset += type.size;
        return value;
    }

    const vertices = [];
    for (let index = 0; index < vertex.count; index += 1) {
        const position = { x: 0, y: 0, z: 0 };
        let gotX = false;
        let gotY = false;
        let gotZ = false;
        for (const property of vertex.properties) {
            const value = readScalar(property.valueType);
            if (property.name === "x") {
                position.x = finiteCoordinate(value, `vertex ${index}`);
                gotX = true;
            } else if (property.name === "y") {
                position.y = finiteCoordinate(value, `vertex ${index}`);
                gotY = true;
            } else if (property.name === "z") {
                position.z = finiteCoordinate(value, `vertex ${index}`);
                gotZ = true;
            }
        }
        if (!gotX || !gotY || !gotZ) {
            plyError("vertex is missing x, y, or z");
        }
        vertices.push(position);
    }

    const faces = [];
    const added = addedOf >= 0 ? [] : null;
    for (let faceIndex = 0; faceIndex < face.count; faceIndex += 1) {
        const triangle = [0, 0, 0];
        for (let propertyIndex = 0; propertyIndex < face.properties.length; propertyIndex += 1) {
            const property = face.properties[propertyIndex];
            if (!property.list) {
                const value = readScalar(property.valueType);
                if (propertyIndex === addedOf) {
                    storeAdded(added, value, faceIndex);
                }
                continue;
            }
            const count = readScalar(property.countType);
            if (count < 0 || count > 1000000) {
                plyError("face vertex list is too long");
            }
            if (propertyIndex === indexOf) {
                if (count !== 3) {
                    plyError(`only triangle faces are supported (face ${faceIndex} has ${count} vertices)`);
                }
                for (let corner = 0; corner < 3; corner += 1) {
                    const index = readScalar(property.valueType);
                    if (index < 0 || index >= vertices.length) {
                        plyError(`face ${faceIndex} references out-of-range vertex ${index}`);
                    }
                    triangle[corner] = index;
                }
            } else {
                for (let skip = 0; skip < count; skip += 1) {
                    readScalar(property.valueType);
                }
            }
        }
        faces.push(triangle[0], triangle[1], triangle[2]);
    }
    if (offset !== bytes.length) {
        plyError(`unexpected extra data after the declared elements (${bytes.length - offset} extra bytes)`);
    }
    const packed = packIndexed(vertices, faces, added ? new Uint8Array(added) : null);
    packed.formatLabel = "PLY binary";
    return packed;
}

function startsWithSolid(bytes) {
    let index = 0;
    if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
        index = 3;
    }
    while (index < bytes.length && bytes[index] <= 32) {
        index += 1;
    }
    const solid = [0x73, 0x6f, 0x6c, 0x69, 0x64];
    if (index + 5 > bytes.length) {
        return false;
    }
    for (let character = 0; character < 5; character += 1) {
        if ((bytes[index + character] | 32) !== solid[character]) {
            return false;
        }
    }
    if (index + 5 < bytes.length) {
        const next = bytes[index + 5];
        const alphanumeric = (next >= 48 && next <= 57) || (next >= 65 && next <= 90) ||
            (next >= 97 && next <= 122);
        if (alphanumeric) {
            return false;
        }
    }
    return true;
}

function containsBytes(bytes, word) {
    const needle = [];
    for (let index = 0; index < word.length; index += 1) {
        needle.push(word.charCodeAt(index));
    }
    for (let start = 0; start + needle.length <= bytes.length; start += 1) {
        let match = true;
        for (let index = 0; index < needle.length; index += 1) {
            if ((bytes[start + index] | 32) !== needle[index]) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

function binarySizeMatches(bytes) {
    if (bytes.length < 84) {
        return false;
    }
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const count = view.getUint32(80, true);
    return 84 + count * 50 === bytes.length;
}

function stlIsAscii(bytes) {
    let hasNull = false;
    for (let index = 0; index < bytes.length; index += 1) {
        if (bytes[index] === 0) {
            hasNull = true;
            break;
        }
    }
    if (!startsWithSolid(bytes) || hasNull) {
        return false;
    }
    if (binarySizeMatches(bytes) && !containsBytes(bytes, "facet") && !containsBytes(bytes, "endsolid")) {
        return false;
    }
    return true;
}

function parseStl(bytes) {
    if (stlIsAscii(bytes)) {
        return parseStlAscii(bytes);
    }
    return parseStlBinary(bytes);
}

function parseStlAscii(bytes) {
    let text = new TextDecoder("utf-8").decode(bytes);
    if (text.charCodeAt(0) === 0xfeff) {
        text = text.slice(1);
    }
    const tokens = text.trim().length === 0 ? [] : text.trim().split(/\s+/);
    const corners = [];
    let index = 0;
    let facet = 0;
    const next = () => {
        if (index >= tokens.length) {
            stlError(`unexpected end of file in facet ${facet}`);
        }
        const token = tokens[index];
        index += 1;
        return token;
    };
    const same = (token, literal) => token.toLowerCase() === literal;
    while (index < tokens.length) {
        const token = tokens[index];
        if (same(token, "endsolid")) {
            break;
        }
        if (!same(token, "facet")) {
            index += 1;
            continue;
        }
        index += 1;
        if (index < tokens.length && same(tokens[index], "normal")) {
            index += 1;
            for (let component = 0; component < 3; component += 1) {
                const value = next();
                if (!FLOAT_TOKEN.test(value) || !Number.isFinite(Number(value))) {
                    stlError(`invalid number '${value}' in facet ${facet}`);
                }
            }
        }
        const outer = next();
        const loop = next();
        if (!same(outer, "outer") || !same(loop, "loop")) {
            stlError(`expected 'outer loop' in facet ${facet}`);
        }
        for (let corner = 0; corner < 3; corner += 1) {
            const word = next();
            if (!same(word, "vertex")) {
                stlError(`expected 'vertex' in facet ${facet}`);
            }
            const x = Number(next());
            const y = Number(next());
            const z = Number(next());
            if (![x, y, z].every((value) => Number.isFinite(value))) {
                stlError(`invalid vertex in facet ${facet}`);
            }
            corners.push({ x, y, z });
        }
        const endloop = next();
        const endfacet = next();
        if (!same(endloop, "endloop") || !same(endfacet, "endfacet")) {
            stlError(`expected 'endloop endfacet' in facet ${facet}`);
        }
        facet += 1;
    }
    const packed = weldTriangles(corners);
    packed.added = null;
    packed.formatLabel = "STL ASCII";
    return packed;
}

function parseStlBinary(bytes) {
    if (bytes.length < 84) {
        stlError("truncated header");
    }
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const count = view.getUint32(80, true);
    if (84 + count * 50 > bytes.length) {
        stlError("triangle count exceeds file size");
    }
    if (84 + count * 50 < bytes.length) {
        stlError(`unexpected extra data after the declared triangles (${bytes.length - (84 + count * 50)} extra bytes)`);
    }
    const corners = [];
    let offset = 84;
    for (let triangle = 0; triangle < count; triangle += 1) {
        offset += 12;
        for (let corner = 0; corner < 3; corner += 1) {
            const x = view.getFloat32(offset, true);
            const y = view.getFloat32(offset + 4, true);
            const z = view.getFloat32(offset + 8, true);
            offset += 12;
            if (![x, y, z].every((value) => Number.isFinite(value))) {
                stlError(`non-finite coordinate in triangle ${triangle}`);
            }
            corners.push({ x, y, z });
        }
        offset += 2;
    }
    const packed = weldTriangles(corners);
    packed.added = null;
    packed.formatLabel = "STL binary";
    return packed;
}

// Cap on drawn problem-edge segments per kind (boundary, non-manifold).
// Counts stay exact; only the segment lists stop here, so a pathological
// mesh cannot make the viewer allocate unbounded line geometry. Matches
// kMaxProblemEdgeSegments in include/meshready/types.hpp, which caps the
// segments the WebAssembly repair returns.
export const MAX_PROBLEM_EDGE_SEGMENTS = 200000;

// A face that uses the same vertex index twice has no area. The C++
// loader skips such faces (HalfedgeMesh::from_soup), so the viewer keeps
// them out of every count and draws them nowhere; diagnoseMesh reports how
// many there were.
export function isDegenerateAt(indices, base) {
    const a = indices[base];
    const b = indices[base + 1];
    const c = indices[base + 2];
    return a === b || b === c || c === a;
}

// Most floating pieces / filled patches listed by name. Larger counts are
// still drawn and counted; the list keeps the largest ones.
export const MAX_LISTED_PIECES = 500;

// Bounding box, size and centre of a set of faces, for the piece lists.
function pieceBox(positions, indices, faces) {
    const min = [Infinity, Infinity, Infinity];
    const max = [-Infinity, -Infinity, -Infinity];
    for (const face of faces) {
        for (let corner = 0; corner < 3; corner += 1) {
            const vertex = indices[face * 3 + corner];
            for (let axis = 0; axis < 3; axis += 1) {
                const value = positions[vertex * 3 + axis];
                if (value < min[axis]) min[axis] = value;
                if (value > max[axis]) max[axis] = value;
            }
        }
    }
    return {
        min,
        max,
        size: [max[0] - min[0], max[1] - min[1], max[2] - min[2]],
        center: [(min[0] + max[0]) / 2, (min[1] + max[1]) / 2, (min[2] + max[2]) / 2],
    };
}

function byFacesThenSize(a, b) {
    if (a.faces !== b.faces) {
        return b.faces - a.faces;
    }
    return Math.hypot(...b.size) - Math.hypot(...a.size);
}

// Problem edges for coloring: boundary/open edges (exactly one triangle,
// drawn red) and non-manifold edges (three or more triangles, or two
// triangles using the edge in the same direction, drawn pink/magenta).
// This mirrors the C++ half-edge definitions, so a manually loaded mesh
// colors the same way a repaired one does. Segment lists are capped at
// MAX_PROBLEM_EDGE_SEGMENTS per kind; counts and truncated flags say when
// the drawing is incomplete.
export function problemEdges(positions, indices) {
    const vertexCount = positions.length / 3;
    const edges = new Map();
    // Numeric key instead of a "low,high" string: low * vertexCount + high
    // is unique for indices below vertexCount (parsing guarantees that) and
    // stays an exact integer while vertexCount^2 < 2^53, i.e. up to about
    // 94 million vertices. A 100 MB file holds far fewer than that, so the
    // key cannot collide or lose precision here. (low * 2**32 + high would
    // exceed Number.MAX_SAFE_INTEGER for large indices.)
    // The value packs the incident-face count and a direction mask
    // (1 = low->high seen, 2 = high->low seen) as count * 4 + mask, so a
    // same-direction pair (count 2, mask 1 or 2) is told apart from a
    // manifold pair (count 2, mask 3) without storing an object per edge.
    const touch = (i, j) => {
        if (i === j) {
            return;
        }
        const low = i < j ? i : j;
        const high = i < j ? j : i;
        const key = low * vertexCount + high;
        const packed = edges.get(key) || 0;
        const count = Math.floor(packed / 4) + 1;
        const mask = (packed % 4) | (i === low ? 1 : 2);
        edges.set(key, count * 4 + mask);
    };
    for (let index = 0; index < indices.length; index += 3) {
        // A face that uses one vertex twice is dropped by the C++ loader
        // (degenerate_faces_skipped), so it must not count here either;
        // otherwise its doubled edge reads as non-manifold.
        if (isDegenerateAt(indices, index)) {
            continue;
        }
        touch(indices[index], indices[index + 1]);
        touch(indices[index + 1], indices[index + 2]);
        touch(indices[index + 2], indices[index]);
    }
    const boundarySegments = [];
    const nonManifoldSegments = [];
    let boundaryCount = 0;
    let nonManifoldCount = 0;
    for (const [key, packed] of edges) {
        const count = Math.floor(packed / 4);
        const mask = packed % 4;
        const isBoundary = count === 1;
        const isNonManifold = count >= 3 || (count === 2 && mask !== 3);
        if (!isBoundary && !isNonManifold) {
            continue;
        }
        const segments = isBoundary ? boundarySegments : nonManifoldSegments;
        if (isBoundary) {
            boundaryCount += 1;
        } else {
            nonManifoldCount += 1;
        }
        if (segments.length / 6 >= MAX_PROBLEM_EDGE_SEGMENTS) {
            continue;
        }
        const low = Math.floor(key / vertexCount);
        const high = key % vertexCount;
        segments.push(
            positions[low * 3], positions[low * 3 + 1], positions[low * 3 + 2],
            positions[high * 3], positions[high * 3 + 1], positions[high * 3 + 2],
        );
    }
    return {
        boundary: new Float32Array(boundarySegments),
        boundaryCount,
        boundaryTruncated: boundaryCount > boundarySegments.length / 6,
        nonManifold: new Float32Array(nonManifoldSegments),
        nonManifoldCount,
        nonManifoldTruncated: nonManifoldCount > nonManifoldSegments.length / 6,
    };
}

// Undirected edges used by exactly one triangle. Non-manifold edges (more
// than two faces) are not included. Kept for callers that only need the
// boundary; problemEdges above computes both kinds in one pass.
export function boundaryEdges(positions, indices) {
    const problem = problemEdges(positions, indices);
    return { positions: problem.boundary, count: problem.boundaryCount };
}

// Load-time diagnosis for the step-2 verdict, computed in the parse worker
// so the user sees counts immediately after loading, before any repair.
// This is a display-side summary only: the authoritative numbers still
// come from the C++ report after Repair (checklist before/after), which
// also covers near-duplicate points within an epsilon. Here duplicate
// points are exact-position duplicates only, matching what a PLY seam or
// an unwelded scan shows; STL input is already exact-welded by the parser,
// so it normally reports zero.
//
// Degenerate faces (a vertex index used twice) are counted on their own
// and left out of everything else, as the C++ loader drops them.
//
// boundaryLoops counts connected components of the boundary-edge graph.
// For a clean open surface each component is one loop; at a pinched vertex
// two loops can share a vertex and count as one component, so this is a
// lower bound there. components counts face-connected components (faces
// sharing a vertex), so floating fragments show up as components - 1.
//
// holes is boundaryLoops minus one outer boundary for every component that
// has a boundary at all, so the open rim of a floating fragment counts as
// floating, not as a hole. This follows the usual outcome of the C++ rule
// (the largest boundary of each piece is its outer boundary); the C++ rule
// also weighs the opening's area, so the step-4 report stays authoritative.
//
// openHoles lists every loop that is not its piece's outer boundary (the
// loops the holes count counts), most edges first, with its edge count and
// the bounding box of its corners, so the viewer can jump to holes that
// are still open.
//
// fragments lists every component except the largest (by face count, the
// one "Remove floating" keeps), largest first, with its face count,
// boundary edges and bounding box; fragmentMask marks their faces so the
// view can colour them.
export function diagnoseMesh(positions, indices, problem) {
    const vertexCount = positions.length / 3;
    const faceCount = indices.length / 3;

    const degenerate = new Uint8Array(faceCount);
    let degenerateFaces = 0;
    for (let face = 0; face < faceCount; face += 1) {
        if (isDegenerateAt(indices, face * 3)) {
            degenerate[face] = 1;
            degenerateFaces += 1;
        }
    }
    const validFaces = faceCount - degenerateFaces;

    // Exact duplicate vertices: group by exact position. Float32 values
    // stringify losslessly enough for grouping (same bits, same string;
    // -0 and +0 both stringify as "0", matching the CLI weld key).
    const positionCounts = new Map();
    for (let vertex = 0; vertex < vertexCount; vertex += 1) {
        const key = `${positions[vertex * 3]},${positions[vertex * 3 + 1]},${positions[vertex * 3 + 2]}`;
        positionCounts.set(key, (positionCounts.get(key) || 0) + 1);
    }
    let duplicateGroups = 0;
    let duplicateVertices = 0;
    for (const count of positionCounts.values()) {
        if (count > 1) {
            duplicateGroups += 1;
            duplicateVertices += count - 1;
        }
    }

    // Face-connected components via union-find over shared vertices.
    const parent = new Int32Array(faceCount);
    for (let face = 0; face < faceCount; face += 1) {
        parent[face] = face;
    }
    const find = (face) => {
        let root = face;
        while (parent[root] !== root) {
            root = parent[root];
        }
        while (parent[face] !== root) {
            const next = parent[face];
            parent[face] = root;
            face = next;
        }
        return root;
    };
    const firstFaceAtVertex = new Int32Array(vertexCount).fill(-1);
    for (let face = 0; face < faceCount; face += 1) {
        if (degenerate[face]) {
            continue;
        }
        for (let corner = 0; corner < 3; corner += 1) {
            const vertex = indices[face * 3 + corner];
            if (vertex < 0 || vertex >= vertexCount) {
                continue;
            }
            if (firstFaceAtVertex[vertex] < 0) {
                firstFaceAtVertex[vertex] = face;
            } else {
                const a = find(face);
                const b = find(firstFaceAtVertex[vertex]);
                if (a !== b) {
                    parent[a] = b;
                }
            }
        }
    }
    // Component ids in order of first face, so ties keep the earliest
    // piece as the largest, like remove_small_components.
    const componentOfRoot = new Map();
    const componentOfFace = new Int32Array(faceCount).fill(-1);
    const componentFaces = [];
    for (let face = 0; face < faceCount; face += 1) {
        if (degenerate[face]) {
            continue;
        }
        const root = find(face);
        let component = componentOfRoot.get(root);
        if (component === undefined) {
            component = componentFaces.length;
            componentOfRoot.set(root, component);
            componentFaces.push([]);
        }
        componentOfFace[face] = component;
        componentFaces[component].push(face);
    }
    const components = componentFaces.length;
    const componentOfVertex = (vertex) => {
        const face = firstFaceAtVertex[vertex];
        return face < 0 ? -1 : componentOfFace[face];
    };

    // Boundary loops: connected components of the boundary-edge graph.
    // Boundary segments are endpoint coordinates, not indices, so rebuild
    // the graph from vertex indices of edges used by exactly one face.
    const edgeUse = new Map();
    const touch = (i, j) => {
        if (i === j) {
            return;
        }
        const low = i < j ? i : j;
        const high = i < j ? j : i;
        const key = low * vertexCount + high;
        edgeUse.set(key, (edgeUse.get(key) || 0) + 1);
    };
    for (let face = 0; face < faceCount; face += 1) {
        if (degenerate[face]) {
            continue;
        }
        const index = face * 3;
        touch(indices[index], indices[index + 1]);
        touch(indices[index + 1], indices[index + 2]);
        touch(indices[index + 2], indices[index]);
    }
    const boundaryNeighbours = new Map();
    const boundaryEdgesOfComponent = new Int32Array(components);
    for (const [key, count] of edgeUse) {
        if (count !== 1) {
            continue;
        }
        const low = Math.floor(key / vertexCount);
        const high = key % vertexCount;
        const component = componentOfVertex(low);
        if (component >= 0) {
            boundaryEdgesOfComponent[component] += 1;
        }
        if (!boundaryNeighbours.has(low)) boundaryNeighbours.set(low, []);
        if (!boundaryNeighbours.has(high)) boundaryNeighbours.set(high, []);
        boundaryNeighbours.get(low).push(high);
        boundaryNeighbours.get(high).push(low);
    }
    let boundaryLoops = 0;
    const componentsWithBoundary = new Set();
    const seen = new Set();
    // Every loop with its piece, edge count and corners, so the loops that
    // are not a piece's outer boundary can be listed as open holes.
    const loops = [];
    for (const start of boundaryNeighbours.keys()) {
        if (seen.has(start)) {
            continue;
        }
        boundaryLoops += 1;
        const component = componentOfVertex(start);
        componentsWithBoundary.add(component);
        const loopVertices = [start];
        let degreeSum = 0;
        const stack = [start];
        seen.add(start);
        while (stack.length > 0) {
            const vertex = stack.pop();
            const neighbours = boundaryNeighbours.get(vertex) || [];
            degreeSum += neighbours.length;
            for (const next of neighbours) {
                if (!seen.has(next)) {
                    seen.add(next);
                    stack.push(next);
                    loopVertices.push(next);
                }
            }
        }
        loops.push({ component, edges: degreeSum / 2, vertices: loopVertices });
    }
    const outerBoundaries = componentsWithBoundary.size;
    // The outer boundary of a piece is its loop with the most edges (the
    // first one on a tie), the same rule as the holes count above.
    const outerLoopOf = new Map();
    loops.forEach((loop, index) => {
        const current = outerLoopOf.get(loop.component);
        if (current === undefined || loop.edges > loops[current].edges) {
            outerLoopOf.set(loop.component, index);
        }
    });
    const openHoles = [];
    loops.forEach((loop, index) => {
        if (outerLoopOf.get(loop.component) === index) {
            return;
        }
        const min = [Infinity, Infinity, Infinity];
        const max = [-Infinity, -Infinity, -Infinity];
        for (const vertex of loop.vertices) {
            for (let axis = 0; axis < 3; axis += 1) {
                const value = positions[vertex * 3 + axis];
                if (value < min[axis]) min[axis] = value;
                if (value > max[axis]) max[axis] = value;
            }
        }
        openHoles.push({
            edges: loop.edges,
            min,
            max,
            size: [max[0] - min[0], max[1] - min[1], max[2] - min[2]],
            center: [(min[0] + max[0]) / 2, (min[1] + max[1]) / 2, (min[2] + max[2]) / 2],
        });
    });
    openHoles.sort((a, b) => b.edges - a.edges || Math.hypot(...b.size) - Math.hypot(...a.size));

    let largest = -1;
    for (let component = 0; component < components; component += 1) {
        if (largest < 0 || componentFaces[component].length > componentFaces[largest].length) {
            largest = component;
        }
    }
    const fragmentMask = new Uint8Array(faceCount);
    const fragments = [];
    for (let component = 0; component < components; component += 1) {
        if (component === largest) {
            continue;
        }
        for (const face of componentFaces[component]) {
            fragmentMask[face] = 1;
        }
        fragments.push({
            faces: componentFaces[component].length,
            boundaryEdges: boundaryEdgesOfComponent[component],
            ...pieceBox(positions, indices, componentFaces[component]),
        });
    }
    fragments.sort(byFacesThenSize);

    return {
        vertices: vertexCount,
        faces: faceCount,
        validFaces,
        degenerateFaces,
        boundaryLoops,
        outerBoundaries,
        holes: Math.max(boundaryLoops - outerBoundaries, 0),
        boundaryEdges: problem ? problem.boundaryCount : 0,
        nonManifoldEdges: problem ? problem.nonManifoldCount : 0,
        components,
        floatingFragments: Math.max(components - 1, 0),
        fragments: fragments.slice(0, MAX_LISTED_PIECES),
        fragmentsTruncated: fragments.length > MAX_LISTED_PIECES,
        fragmentMask,
        openHoles: openHoles.slice(0, MAX_LISTED_PIECES),
        openHolesTruncated: openHoles.length > MAX_LISTED_PIECES,
        duplicateGroups,
        duplicateVertices,
        closedShell: validFaces > 0 && boundaryLoops === 0 &&
            (!problem || problem.nonManifoldCount === 0),
    };
}

// An old face whose height is under this fraction of its longest edge is a
// sliver: too thin to see, with a normal that can point anywhere. Bends
// against it are left out, as the repair leaves them out (kBendMinHeightRatio).
export const BEND_MIN_HEIGHT_RATIO = 0.05;

// Sharpest bends of each patch, in degrees: the largest angle between the
// normals of a patch face and an old face it shares an edge with (rim), and
// of two patch faces that share an edge (inner). 0 is flat, 180 folded flat
// back. Pairs with an old sliver are skipped. Keyed by the patch's root face
// from `find`.
function patchBends(positions, indices, added, find) {
    const faceCount = indices.length / 3;
    const vertexCount = positions.length / 3;
    const normal = (face) => {
        const a = indices[face * 3] * 3;
        const b = indices[face * 3 + 1] * 3;
        const c = indices[face * 3 + 2] * 3;
        const ux = positions[b] - positions[a];
        const uy = positions[b + 1] - positions[a + 1];
        const uz = positions[b + 2] - positions[a + 2];
        const vx = positions[c] - positions[a];
        const vy = positions[c + 1] - positions[a + 1];
        const vz = positions[c + 2] - positions[a + 2];
        return [uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx];
    };
    const thin = (face, n) => {
        let longest = 0;
        for (let corner = 0; corner < 3; corner += 1) {
            const p = indices[face * 3 + corner] * 3;
            const q = indices[face * 3 + (corner + 1) % 3] * 3;
            longest = Math.max(longest, Math.hypot(positions[q] - positions[p], positions[q + 1] - positions[p + 1],
                positions[q + 2] - positions[p + 2]));
        }
        return !(Math.hypot(...n) >= BEND_MIN_HEIGHT_RATIO * longest * longest);
    };
    const angle = (n, m) => {
        const length = Math.hypot(...n) * Math.hypot(...m);
        if (!(length > 0)) {
            return 180;
        }
        const cosine = Math.max(-1, Math.min(1, (n[0] * m[0] + n[1] * m[1] + n[2] * m[2]) / length));
        return Math.acos(cosine) * 180 / Math.PI;
    };
    const key = (u, v) => (u < v ? u * vertexCount + v : v * vertexCount + u);
    // Edges of the added faces, then any other face on the same edges.
    const byEdge = new Map();
    const visit = (face, onlyKnown) => {
        for (let corner = 0; corner < 3; corner += 1) {
            const k = key(indices[face * 3 + corner], indices[face * 3 + (corner + 1) % 3]);
            const list = byEdge.get(k);
            if (list) {
                list.push(face);
            } else if (!onlyKnown) {
                byEdge.set(k, [face]);
            }
        }
    };
    for (let face = 0; face < faceCount; face += 1) {
        if (added[face]) {
            visit(face, false);
        }
    }
    for (let face = 0; face < faceCount; face += 1) {
        if (!added[face]) {
            visit(face, true);
        }
    }
    const bends = new Map();
    for (const list of byEdge.values()) {
        if (list.length !== 2) {
            continue;
        }
        const [first, second] = list;
        const inner = added[first] && added[second];
        const root = find(added[first] ? first : second);
        const n1 = normal(first);
        const n2 = normal(second);
        if ((!added[first] && thin(first, n1)) || (!added[second] && thin(second, n2))) {
            continue;  // an old sliver
        }
        const value = angle(n1, n2);
        const bend = bends.get(root) || { rim: 0, inner: 0 };
        if (inner) {
            bend.inner = Math.max(bend.inner, value);
        } else {
            bend.rim = Math.max(bend.rim, value);
        }
        bends.set(root, bend);
    }
    return bends;
}

// Patches added by hole filling: the faces whose PLY added flag is set,
// grouped into pieces that share a vertex, largest first, so the viewer
// can list each filled hole and jump to it.
export function addedPatches(positions, indices, added) {
    if (!added) {
        return { patches: [], count: 0, truncated: false };
    }
    const faceCount = indices.length / 3;
    const vertexCount = positions.length / 3;
    const parent = new Int32Array(faceCount);
    for (let face = 0; face < faceCount; face += 1) {
        parent[face] = face;
    }
    const find = (face) => {
        while (parent[face] !== face) {
            parent[face] = parent[parent[face]];
            face = parent[face];
        }
        return face;
    };
    const firstAddedAtVertex = new Int32Array(vertexCount).fill(-1);
    for (let face = 0; face < faceCount; face += 1) {
        if (!added[face]) {
            continue;
        }
        for (let corner = 0; corner < 3; corner += 1) {
            const vertex = indices[face * 3 + corner];
            if (firstAddedAtVertex[vertex] < 0) {
                firstAddedAtVertex[vertex] = face;
            } else {
                const a = find(face);
                const b = find(firstAddedAtVertex[vertex]);
                if (a !== b) {
                    parent[a] = b;
                }
            }
        }
    }
    const groups = new Map();
    for (let face = 0; face < faceCount; face += 1) {
        if (!added[face]) {
            continue;
        }
        const root = find(face);
        if (!groups.has(root)) {
            groups.set(root, []);
        }
        groups.get(root).push(face);
    }
    const bends = patchBends(positions, indices, added, find);
    const patches = [];
    for (const [root, faces] of groups) {
        const bend = bends.get(root) || { rim: 0, inner: 0 };
        patches.push({
            faces: faces.length,
            rimBend: bend.rim,
            innerBend: bend.inner,
            ...pieceBox(positions, indices, faces),
        });
    }
    patches.sort(byFacesThenSize);
    return {
        patches: patches.slice(0, MAX_LISTED_PIECES),
        count: patches.length,
        truncated: patches.length > MAX_LISTED_PIECES,
    };
}

// Plain text of the repair report's hole diagnosis, one line per hole, most
// patch faces first (the order of the Filled patches list). Only numbers and
// fixed words from the report: nothing else from the file.
export function holeDiagnosisText(fill) {
    const items = fill && Array.isArray(fill.hole_diagnosis) ? fill.hole_diagnosis.filter((item) => item) : [];
    const num = (value, digits = 0) => {
        const n = Number(value);
        return Number.isFinite(n) && n >= 0 ? n.toFixed(digits) : "-";
    };
    const word = (value) => (typeof value === "string" && value ? value : "-");
    const sorted = [...items].sort((a, b) => (Number(b.faces_added) || 0) - (Number(a.faces_added) || 0));
    const lines = [`MeshReady hole diagnosis v2, ${sorted.length} holes`];
    sorted.forEach((item, index) => {
        const signed = Array.isArray(item.center)
            ? item.center.map((value) => (Number.isFinite(Number(value)) ? Number(value).toFixed(2) : "-")).join(",")
            : "-";
        const pieces = Array.isArray(item.pieces) && item.pieces.length ? item.pieces.map((p) => num(p)).join(",") : "-";
        lines.push([
            `#${index + 1}`,
            `edges ${num(item.edges)}`,
            `at ${signed}`,
            `result ${word(item.result)}`,
            `faces ${num(item.faces_added)}`,
            `new_vertices ${num(item.vertices_added)}`,
            `lid ${num(item.lid_bend)}`,
            `smooth ${num(item.smooth_bend)} (${word(item.smooth_note)})`,
            `membrane ${num(item.membrane_bend)} (${word(item.membrane_note)})`,
            `rim_slivers ${num(item.rim_slivers)}`,
            `fold_edges ${num(item.fold_edges)}`,
            `max_fold ${num(item.max_fold)}`,
            `pieces ${pieces}`,
            `flaps ${num(item.flaps_found)}`,
            `opened ${num(item.opened_bend)} (${word(item.flap_note)})`,
            `trimmed ${num(item.folded_bend)} (${word(item.fold_note)}, ${num(item.fold_faces)} faces)`,
        ].join(" | "));
    });
    return lines.join("\n");
}
