#pragma once

#include "meshready/types.hpp"

#include <array>
#include <vector>

// Tiny triangle meshes used by the tests. Coordinates are exact in float32
// so binary STL and binary PLY round-trips compare equal.

inline meshready::TriangleSoup make_tetrahedron() {
    meshready::TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0},
        {1, 0, 0},
        {0, 1, 0},
        {0, 0, 1},
    };
    // Outward faces of a tetrahedron.
    soup.faces = {
        {0, 2, 1},
        {0, 1, 3},
        {0, 3, 2},
        {1, 2, 3},
    };
    return soup;
}

inline meshready::TriangleSoup make_cube() {
    meshready::TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
        {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1},
    };
    soup.faces = {
        {0, 3, 2}, {0, 2, 1},  // bottom, outward -Z
        {4, 5, 6}, {4, 6, 7},  // top, outward +Z
        {0, 1, 5}, {0, 5, 4},  // y = 0, outward -Y
        {1, 2, 6}, {1, 6, 5},  // x = 1, outward +X
        {2, 3, 7}, {2, 7, 6},  // y = 1, outward +Y
        {3, 0, 4}, {3, 4, 7},  // x = 0, outward -X
    };
    return soup;
}

// Closed cube with the top quad (two triangles) removed: one boundary loop.
inline meshready::TriangleSoup make_open_cube() {
    meshready::TriangleSoup cube = make_cube();
    meshready::TriangleSoup soup;
    soup.vertices = cube.vertices;
    for (std::size_t index = 0; index < cube.faces.size(); ++index) {
        if (index == 2 || index == 3) {
            continue;
        }
        soup.faces.push_back(cube.faces[index]);
    }
    return soup;
}

// Side faces only: a topological tube with two boundary loops.
inline meshready::TriangleSoup make_open_tube() {
    meshready::TriangleSoup cube = make_cube();
    meshready::TriangleSoup soup;
    soup.vertices = cube.vertices;
    for (std::size_t index = 4; index < cube.faces.size(); ++index) {
        soup.faces.push_back(cube.faces[index]);
    }
    return soup;
}

inline meshready::TriangleSoup make_single_triangle() {
    meshready::TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    soup.faces = {{0, 1, 2}};
    return soup;
}

inline meshready::TriangleSoup make_two_triangles() {
    meshready::TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {2, 0, 0}, {3, 0, 0}, {2, 1, 0},
    };
    soup.faces = {{0, 1, 2}, {3, 4, 5}};
    return soup;
}

// Two triangles that meet at one vertex and share no edge.
inline meshready::TriangleSoup make_vertex_touching_triangles() {
    meshready::TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-1, 0, 0},
    };
    soup.faces = {{0, 1, 2}, {0, 3, 4}};
    return soup;
}

// Three triangles share the edge from vertex 0 to vertex 1.
inline meshready::TriangleSoup make_nonmanifold_fan() {
    meshready::TriangleSoup soup;
    soup.vertices = {
        {0, 0, 0}, {1, 0, 0}, {0.5, 1, 0}, {0.5, 0.25, 1}, {0.5, 0.25, -1},
    };
    soup.faces = {{0, 1, 2}, {0, 1, 3}, {0, 1, 4}};
    return soup;
}

// Two triangles use edge 0-1 in the same direction.
inline meshready::TriangleSoup make_same_direction_pair() {
    meshready::TriangleSoup soup;
    soup.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    soup.faces = {{0, 1, 2}, {0, 1, 3}};
    return soup;
}
