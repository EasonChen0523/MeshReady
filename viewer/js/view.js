import * as THREE from "../vendor/three.module.js";
import { OrbitControls } from "../vendor/controls/OrbitControls.js";

// Eye-comfort themes matching styles.css: soft backgrounds (no pure
// black/white glare) and desaturated problem-edge colours that stay
// distinguishable: muted rose for boundary/open, muted violet-pink for
// non-manifold edges (shared by 3+ faces, or two faces in the same
// direction).
const THEMES = {
    light: {
        background: 0xe9e5da, mesh: 0x8fa3b5, added: 0xc98a1e,
        boundary: 0xc8505f, nonManifold: 0xa85bb5, floating: 0x14998a, marker: 0x2b6fd6,
        hemiSky: 0xffffff, hemiGround: 0xb8b0a0, key: 0xfff6e8, fill: 0xc8d6e2,
    },
    dark: {
        background: 0x262d37, mesh: 0xb9c6d4, added: 0xd9a84a,
        boundary: 0xe08a94, nonManifold: 0xcf9ad9, floating: 0x4fd6c2, marker: 0x8fc2ff,
        hemiSky: 0xe8edf2, hemiGround: 0x3a4350, key: 0xf2ead9, fill: 0xa9bfd2,
    },
};
const darkQuery = window.matchMedia("(prefers-color-scheme: dark)");
function currentTheme() {
    return darkQuery.matches ? THEMES.dark : THEMES.light;
}

function geometryFrom(positions, indices) {
    const geometry = new THREE.BufferGeometry();
    geometry.setAttribute("position", new THREE.BufferAttribute(positions, 3));
    if (indices.length > 0) {
        geometry.setIndex(new THREE.BufferAttribute(indices, 1));
    }
    geometry.computeVertexNormals();
    return geometry;
}

// Faces are split into three draw groups: base, added (hole-filling
// patches, amber) and floating (every component but the largest, teal).
// A face that is both added and floating is drawn as added. Faces that use
// one vertex twice are drawn nowhere: they have no area and the repair
// drops them.
function splitFaces(indices, added, floating) {
    const base = [];
    const addedOut = [];
    const floatingOut = [];
    const faces = indices.length / 3;
    for (let face = 0; face < faces; face += 1) {
        const a = indices[face * 3];
        const b = indices[face * 3 + 1];
        const c = indices[face * 3 + 2];
        if (a === b || b === c || c === a) {
            continue;
        }
        const target = added && added[face] ? addedOut : (floating && floating[face] ? floatingOut : base);
        target.push(a, b, c);
    }
    return {
        base: new Uint32Array(base),
        added: new Uint32Array(addedOut),
        floating: new Uint32Array(floatingOut),
    };
}

// Positions of the vertices a set of triangles uses, once each, so tiny
// pieces (a lone sub-millimetre triangle) stay visible as fixed-size dots
// at any zoom. Capped so a mesh made of debris cannot allocate without
// bound; the faces are still drawn.
const MAX_MARKER_POINTS = 200000;
function vertexPoints(positions, triangles) {
    const seen = new Set();
    const coords = [];
    for (let index = 0; index < triangles.length && seen.size < MAX_MARKER_POINTS; index += 1) {
        const vertex = triangles[index];
        if (seen.has(vertex)) {
            continue;
        }
        seen.add(vertex);
        coords.push(positions[vertex * 3], positions[vertex * 3 + 1], positions[vertex * 3 + 2]);
    }
    return new Float32Array(coords);
}

export function createViewport(canvas, onThemeChange) {
    const renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    const scene = new THREE.Scene();
    let theme = currentTheme();
    scene.background = new THREE.Color(theme.background);

    const camera = new THREE.PerspectiveCamera(40, 1, 0.01, 100);
    camera.up.set(0, 0, 1);
    camera.position.set(4, -5, 3);

    const controls = new OrbitControls(camera, canvas);
    controls.target.set(0, 0, 0);
    controls.enableDamping = false;
    // Inspecting a small hole in a large scan needs the wheel to zoom
    // toward the cursor, not the model centre, and panning that follows
    // the screen instead of the ground plane.
    controls.zoomToCursor = true;
    controls.screenSpacePanning = true;
    controls.rotateSpeed = 0.9;
    controls.zoomSpeed = 1.15;
    controls.panSpeed = 0.9;
    controls.update();

    // Double-click a point on the mesh to make it the orbit centre and
    // move halfway closer, so a hole can be centred without panning.
    const raycaster = new THREE.Raycaster();
    canvas.addEventListener("dblclick", (event) => {
        const rect = canvas.getBoundingClientRect();
        const pointer = new THREE.Vector2(
            ((event.clientX - rect.left) / rect.width) * 2 - 1,
            -((event.clientY - rect.top) / rect.height) * 2 + 1,
        );
        raycaster.setFromCamera(pointer, camera);
        const targets = [baseMesh, addedMesh, floatingMesh].filter(Boolean);
        const hits = raycaster.intersectObjects(targets, false);
        if (hits.length === 0) {
            return;
        }
        const point = hits[0].point;
        const offset = camera.position.clone().sub(controls.target);
        controls.target.copy(point);
        camera.position.copy(point).add(offset.multiplyScalar(0.5));
        camera.lookAt(point);
        controls.update();
    });

    const hemi = new THREE.HemisphereLight(theme.hemiSky, theme.hemiGround, 0.85);
    scene.add(hemi);
    const key = new THREE.DirectionalLight(theme.key, 1.05);
    key.position.set(4, -3, 8);
    scene.add(key);
    const fill = new THREE.DirectionalLight(theme.fill, 0.4);
    fill.position.set(-5, 4, 2);
    scene.add(fill);

    const material = new THREE.MeshStandardMaterial({
        color: theme.mesh,
        metalness: 0.04,
        roughness: 0.58,
        side: THREE.DoubleSide,
        flatShading: false,
        polygonOffset: true,
        polygonOffsetFactor: 1,
        polygonOffsetUnits: 1,
    });
    const addedMaterial = new THREE.MeshStandardMaterial({
        color: theme.added,
        emissive: 0x6a4a00,
        emissiveIntensity: 0.18,
        metalness: 0.02,
        roughness: 0.42,
        side: THREE.DoubleSide,
        flatShading: false,
        polygonOffset: true,
        polygonOffsetFactor: -1,
        polygonOffsetUnits: -1,
    });
    // Depth-tested so boundary edges on the far side of the scan are
    // hidden by the mesh instead of showing through it.
    const lineMaterial = new THREE.LineBasicMaterial({
        color: theme.boundary,
        depthTest: true,
        depthWrite: false,
    });
    const nonManifoldLineMaterial = new THREE.LineBasicMaterial({
        color: theme.nonManifold,
        depthTest: true,
        depthWrite: false,
    });
    const floatingMaterial = new THREE.MeshStandardMaterial({
        color: theme.floating,
        emissive: 0x004a40,
        emissiveIntensity: 0.25,
        metalness: 0.02,
        roughness: 0.45,
        side: THREE.DoubleSide,
        flatShading: false,
        polygonOffset: true,
        polygonOffsetFactor: -1,
        polygonOffsetUnits: -1,
    });
    // Dots for floating pieces and filled patches. Not depth-tested, so a
    // sub-millimetre fragment behind the arch still shows where it is.
    const floatingPointsMaterial = new THREE.PointsMaterial({
        color: theme.floating, size: 6, sizeAttenuation: false,
        depthTest: false, depthWrite: false, transparent: true, opacity: 0.9,
    });
    const addedPointsMaterial = new THREE.PointsMaterial({
        color: theme.added, size: 4, sizeAttenuation: false,
        depthTest: true, depthWrite: false,
    });

    // Follow system light/dark changes live; points materials are
    // recreated per mesh, so recolour any that exist right now.
    darkQuery.addEventListener("change", () => {
        theme = currentTheme();
        scene.background.set(theme.background);
        hemi.color.set(theme.hemiSky);
        hemi.groundColor.set(theme.hemiGround);
        key.color.set(theme.key);
        fill.color.set(theme.fill);
        material.color.set(theme.mesh);
        addedMaterial.color.set(theme.added);
        lineMaterial.color.set(theme.boundary);
        nonManifoldLineMaterial.color.set(theme.nonManifold);
        floatingMaterial.color.set(theme.floating);
        floatingPointsMaterial.color.set(theme.floating);
        addedPointsMaterial.color.set(theme.added);
        if (marker) marker.material.color.set(theme.marker);
        if (boundaryPoints) boundaryPoints.material.color.set(theme.boundary);
        if (nonManifoldPoints) nonManifoldPoints.material.color.set(theme.nonManifold);
        if (typeof onThemeChange === "function") onThemeChange();
    });

    let lastWidth = 0;
    let lastHeight = 0;
    let lastRatio = 0;
    let payload = null;
    let baseMesh = null;
    let addedMesh = null;
    let boundaryLines = null;
    let boundaryPoints = null;
    let nonManifoldLines = null;
    let nonManifoldPoints = null;
    let floatingMesh = null;
    let floatingPoints = null;
    let addedPoints = null;
    let marker = null;
    let box = new THREE.Box3();
    const display = {
        wireframe: false,
        flat: false,
        showBoundary: true,
        showAdded: true,
        showFloating: true,
    };

    function disposeObject(object) {
        if (!object) {
            return;
        }
        scene.remove(object);
        object.geometry.dispose();
    }

    function rebuild() {
        disposeObject(baseMesh);
        disposeObject(addedMesh);
        disposeObject(boundaryLines);
        disposeObject(boundaryPoints);
        disposeObject(nonManifoldLines);
        disposeObject(nonManifoldPoints);
        disposeObject(floatingMesh);
        disposeObject(floatingPoints);
        disposeObject(addedPoints);
        baseMesh = null;
        floatingMesh = null;
        floatingPoints = null;
        addedPoints = null;
        addedMesh = null;
        boundaryLines = null;
        boundaryPoints = null;
        nonManifoldLines = null;
        nonManifoldPoints = null;
        box.makeEmpty();
        if (!payload || payload.positions.length === 0 || payload.indices.length === 0) {
            return;
        }
        box.setFromBufferAttribute(new THREE.BufferAttribute(payload.positions, 3));
        const highlightAdded = display.showAdded && payload.added && payload.added.some((value) => value !== 0);
        const highlightFloating = display.showFloating && payload.floating &&
            payload.floating.some((value) => value !== 0);
        const groups = splitFaces(payload.indices, highlightAdded ? payload.added : null,
            highlightFloating ? payload.floating : null);
        if (groups.base.length > 0) {
            baseMesh = new THREE.Mesh(geometryFrom(payload.positions, groups.base), material);
            baseMesh.renderOrder = 0;
            scene.add(baseMesh);
        }
        if (groups.added.length > 0) {
            addedMesh = new THREE.Mesh(geometryFrom(payload.positions, groups.added), addedMaterial);
            addedMesh.renderOrder = 1;
            scene.add(addedMesh);
            const pointsGeometry = new THREE.BufferGeometry();
            pointsGeometry.setAttribute("position",
                new THREE.BufferAttribute(vertexPoints(payload.positions, groups.added), 3));
            addedPoints = new THREE.Points(pointsGeometry, addedPointsMaterial);
            addedPoints.renderOrder = 6;
            scene.add(addedPoints);
        }
        if (groups.floating.length > 0) {
            floatingMesh = new THREE.Mesh(geometryFrom(payload.positions, groups.floating), floatingMaterial);
            floatingMesh.renderOrder = 1;
            scene.add(floatingMesh);
            const pointsGeometry = new THREE.BufferGeometry();
            pointsGeometry.setAttribute("position",
                new THREE.BufferAttribute(vertexPoints(payload.positions, groups.floating), 3));
            floatingPoints = new THREE.Points(pointsGeometry, floatingPointsMaterial);
            floatingPoints.renderOrder = 7;
            scene.add(floatingPoints);
        }
        if (payload.boundary && payload.boundary.length > 0) {
            const geometry = new THREE.BufferGeometry();
            geometry.setAttribute("position", new THREE.BufferAttribute(payload.boundary, 3));
            boundaryLines = new THREE.LineSegments(geometry, lineMaterial);
            boundaryLines.renderOrder = 2;
            boundaryLines.visible = display.showBoundary;
            scene.add(boundaryLines);
            // Line width is always 1px, so mark boundary vertices with
            // points as well; a small hole stays visible from far away.
            const pointsGeometry = new THREE.BufferGeometry();
            pointsGeometry.setAttribute("position", new THREE.BufferAttribute(payload.boundary, 3));
            boundaryPoints = new THREE.Points(pointsGeometry, new THREE.PointsMaterial({
                color: theme.boundary,
                size: 4,
                sizeAttenuation: false,
                depthTest: true,
                depthWrite: false,
            }));
            boundaryPoints.renderOrder = 3;
            boundaryPoints.visible = display.showBoundary;
            scene.add(boundaryPoints);
        }
        if (payload.nonManifold && payload.nonManifold.length > 0) {
            const geometry = new THREE.BufferGeometry();
            geometry.setAttribute("position", new THREE.BufferAttribute(payload.nonManifold, 3));
            nonManifoldLines = new THREE.LineSegments(geometry, nonManifoldLineMaterial);
            nonManifoldLines.renderOrder = 4;
            nonManifoldLines.visible = display.showBoundary;
            scene.add(nonManifoldLines);
            const pointsGeometry = new THREE.BufferGeometry();
            pointsGeometry.setAttribute("position",
                new THREE.BufferAttribute(payload.nonManifold, 3));
            nonManifoldPoints = new THREE.Points(pointsGeometry, new THREE.PointsMaterial({
                color: theme.nonManifold,
                size: 5,
                sizeAttenuation: false,
                depthTest: true,
                depthWrite: false,
            }));
            nonManifoldPoints.renderOrder = 5;
            nonManifoldPoints.visible = display.showBoundary;
            scene.add(nonManifoldPoints);
        }
    }

    function applyDisplay() {
        material.wireframe = display.wireframe;
        material.flatShading = display.flat;
        material.needsUpdate = true;
        addedMaterial.flatShading = display.flat;
        addedMaterial.needsUpdate = true;
        floatingMaterial.flatShading = display.flat;
        floatingMaterial.needsUpdate = true;
        if (boundaryLines) {
            boundaryLines.visible = display.showBoundary;
        }
        if (boundaryPoints) {
            boundaryPoints.visible = display.showBoundary;
        }
        if (nonManifoldLines) {
            nonManifoldLines.visible = display.showBoundary;
        }
        if (nonManifoldPoints) {
            nonManifoldPoints.visible = display.showBoundary;
        }
    }

    return {
        camera,
        controls,
        setMesh(next) {
            payload = next;
            rebuild();
            applyDisplay();
        },
        setDisplay(next) {
            const groupsChanged = next.showAdded !== display.showAdded ||
                next.showFloating !== display.showFloating;
            display.wireframe = next.wireframe;
            display.flat = next.flat;
            display.showBoundary = next.showBoundary;
            display.showAdded = next.showAdded;
            display.showFloating = next.showFloating;
            if (groupsChanged) {
                rebuild();
            }
            applyDisplay();
        },
        // Outline one listed piece (a floating fragment or a filled patch)
        // with a box; null clears it. The box is padded to at least
        // minSize so a sub-millimetre piece still gets a visible frame.
        setMarker(min, max, minSize = 0) {
            if (marker) {
                scene.remove(marker);
                marker.geometry.dispose();
                marker.material.dispose();
                marker = null;
            }
            if (!min || !max) {
                return;
            }
            const markerBox = new THREE.Box3(new THREE.Vector3(...min), new THREE.Vector3(...max));
            const size = markerBox.getSize(new THREE.Vector3());
            const pad = new THREE.Vector3(
                Math.max(minSize - size.x, 0) / 2,
                Math.max(minSize - size.y, 0) / 2,
                Math.max(minSize - size.z, 0) / 2,
            );
            markerBox.min.sub(pad);
            markerBox.max.add(pad);
            marker = new THREE.Box3Helper(markerBox, theme.marker);
            marker.material.depthTest = false;
            marker.renderOrder = 8;
            scene.add(marker);
        },
        bounds() {
            return payload && payload.indices.length > 0 ? box : null;
        },
        boundaryBounds() {
            if (!payload || !payload.boundary || payload.boundary.length === 0) {
                return null;
            }
            const boundaryBox = new THREE.Box3();
            boundaryBox.setFromBufferAttribute(new THREE.BufferAttribute(payload.boundary, 3));
            return boundaryBox.isEmpty() ? null : boundaryBox;
        },
        place(position, target) {
            camera.position.copy(position);
            camera.up.set(0, 0, 1);
            controls.target.copy(target);
            camera.lookAt(target);
            camera.updateProjectionMatrix();
            controls.update();
        },
        // Returns true when the canvas size or pixel ratio changed (and
        // the renderer was resized), so the render-on-demand frame loop
        // knows a redraw is needed. Unchanged calls are cheap no-ops.
        resize() {
            const width = canvas.clientWidth;
            const height = canvas.clientHeight;
            if (width < 1 || height < 1) {
                return false;
            }
            const ratio = Math.min(window.devicePixelRatio || 1, 2);
            if (width === lastWidth && height === lastHeight && ratio === lastRatio) {
                return false;
            }
            lastWidth = width;
            lastHeight = height;
            lastRatio = ratio;
            if (renderer.getPixelRatio() !== ratio) {
                renderer.setPixelRatio(ratio);
            }
            renderer.setSize(width, height, false);
            camera.aspect = width / height;
            camera.updateProjectionMatrix();
            return true;
        },
        render() {
            renderer.render(scene, camera);
        },
    };
}
