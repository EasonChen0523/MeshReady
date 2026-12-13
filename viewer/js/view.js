import * as THREE from "three";
import { OrbitControls } from "three/addons/controls/OrbitControls.js";

const VIEW_BACKGROUND = 0x141a22;
const MESH_COLOR = 0xd5dde6;
const ADDED_COLOR = 0xe3a008;
const BOUNDARY_COLOR = 0xff4d6d;
// Pink/magenta for non-manifold edges (shared by 3+ faces, or two faces
// in the same direction), distinct from the red boundary/open edges.
const NON_MANIFOLD_COLOR = 0xff4dff;

function geometryFrom(positions, indices) {
    const geometry = new THREE.BufferGeometry();
    geometry.setAttribute("position", new THREE.BufferAttribute(positions, 3));
    if (indices.length > 0) {
        geometry.setIndex(new THREE.BufferAttribute(indices, 1));
    }
    geometry.computeVertexNormals();
    return geometry;
}

function indicesWithoutAdded(indices, added) {
    const kept = [];
    const faces = indices.length / 3;
    for (let face = 0; face < faces; face += 1) {
        if (added[face]) {
            continue;
        }
        kept.push(indices[face * 3], indices[face * 3 + 1], indices[face * 3 + 2]);
    }
    return new Uint32Array(kept);
}

function indicesOnlyAdded(indices, added) {
    const kept = [];
    const faces = indices.length / 3;
    for (let face = 0; face < faces; face += 1) {
        if (!added[face]) {
            continue;
        }
        kept.push(indices[face * 3], indices[face * 3 + 1], indices[face * 3 + 2]);
    }
    return new Uint32Array(kept);
}

export function createViewport(canvas) {
    const renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    const scene = new THREE.Scene();
    scene.background = new THREE.Color(VIEW_BACKGROUND);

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
        const targets = [baseMesh, addedMesh].filter(Boolean);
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

    scene.add(new THREE.HemisphereLight(0xf7f8fb, 0x2c3644, 0.9));
    const key = new THREE.DirectionalLight(0xffffff, 1.2);
    key.position.set(4, -3, 8);
    scene.add(key);
    const fill = new THREE.DirectionalLight(0x9eb6cc, 0.45);
    fill.position.set(-5, 4, 2);
    scene.add(fill);

    const material = new THREE.MeshStandardMaterial({
        color: MESH_COLOR,
        metalness: 0.04,
        roughness: 0.58,
        side: THREE.DoubleSide,
        flatShading: false,
        polygonOffset: true,
        polygonOffsetFactor: 1,
        polygonOffsetUnits: 1,
    });
    const addedMaterial = new THREE.MeshStandardMaterial({
        color: ADDED_COLOR,
        emissive: 0x6a4a00,
        emissiveIntensity: 0.28,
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
        color: BOUNDARY_COLOR,
        depthTest: true,
        depthWrite: false,
    });
    const nonManifoldLineMaterial = new THREE.LineBasicMaterial({
        color: NON_MANIFOLD_COLOR,
        depthTest: true,
        depthWrite: false,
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
    let box = new THREE.Box3();
    const display = {
        wireframe: false,
        flat: false,
        showBoundary: true,
        showAdded: true,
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
        baseMesh = null;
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
        const highlight = display.showAdded && payload.added && payload.added.some((value) => value !== 0);
        const baseIndices = highlight ? indicesWithoutAdded(payload.indices, payload.added) : payload.indices;
        if (baseIndices.length > 0) {
            baseMesh = new THREE.Mesh(geometryFrom(payload.positions, baseIndices), material);
            baseMesh.renderOrder = 0;
            scene.add(baseMesh);
        }
        if (highlight) {
            const addedIndices = indicesOnlyAdded(payload.indices, payload.added);
            if (addedIndices.length > 0) {
                addedMesh = new THREE.Mesh(geometryFrom(payload.positions, addedIndices), addedMaterial);
                addedMesh.renderOrder = 1;
                scene.add(addedMesh);
            }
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
                color: BOUNDARY_COLOR,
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
                color: NON_MANIFOLD_COLOR,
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
            const addedChanged = next.showAdded !== display.showAdded;
            display.wireframe = next.wireframe;
            display.flat = next.flat;
            display.showBoundary = next.showBoundary;
            display.showAdded = next.showAdded;
            if (addedChanged) {
                rebuild();
            }
            applyDisplay();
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
