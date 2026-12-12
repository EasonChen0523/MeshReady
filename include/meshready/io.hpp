#pragma once

#include "meshready/halfedge_mesh.hpp"

#include <string>
#include <vector>

namespace meshready {

struct ImportedSoup {
    TriangleSoup soup;
    MeshFormat format = MeshFormat::StlAscii;
    // True when the input was a PLY whose vertex x/y/z properties are all
    // double (ASCII or binary), so writing binary float32 output would
    // silently lose coordinate precision. Always false for STL input.
    bool double_precision_input = false;
};

struct LoadedMesh {
    HalfedgeMesh mesh;
    MeshFormat format = MeshFormat::StlAscii;
    // Same meaning as ImportedSoup::double_precision_input.
    bool double_precision_input = false;
};

const char* to_string(MeshFormat format);
bool is_stl(MeshFormat format);

// Format family comes from the .stl or .ply extension. ascii selects the text
// encoding; otherwise the file is binary STL or binary little-endian PLY.
// double_precision selects double (float64) PLY vertex coordinates and is
// only supported for binary PLY output: combining it with ascii or with a
// .stl path throws std::runtime_error. Throws std::runtime_error if the
// extension is not .stl or .ply.
MeshFormat format_from_path(const std::string& path, bool ascii, bool double_precision = false);

// Read a triangle soup. STL corners are not welded; each triangle contributes
// three vertices. PLY indices are the indices stored in the file.
// Throws std::runtime_error on I/O and format errors.
ImportedSoup read_mesh(const std::string& path);

// Throws std::runtime_error on I/O errors, unsupported faces, bad indices,
// non-finite vertex coordinates, or a face with a repeated vertex index.
// A non-empty TriangleSoup::face_added on PLY output writes `property uchar
// added` (one byte per face). The vector must be empty or the same length as
// faces. STL output ignores face_added, so an STL file is unchanged by it.
void write_mesh(const std::string& path, const TriangleSoup& soup, MeshFormat format);

// read_mesh, then build a half-edge mesh. STL is welded by exact position.
// PLY is not welded, so a topological seam can keep two vertices that share
// coordinates. Throws the same exceptions as read_mesh and from_soup.
LoadedMesh load_mesh(const std::string& path);

// Same as load_mesh, but the bytes are already in memory. `name` is a file
// name or path used only to choose .stl or .ply and to label errors. It is
// not opened.
LoadedMesh load_mesh_bytes(const std::vector<unsigned char>& data, const std::string& name);

// Same bytes write_mesh would store for this format. The vector is the file
// contents, with no path involved.
std::vector<unsigned char> write_mesh_bytes(const TriangleSoup& soup, MeshFormat format);

}  // namespace meshready
