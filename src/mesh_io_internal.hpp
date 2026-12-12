#pragma once

#include "meshready/io.hpp"

#include <cmath>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {

// Validate a soup before writing it: size limits, finite coordinates, face
// indices in range, and no face with a repeated vertex index. Zero-area
// faces whose indices are distinct (collinear or coincident corners) are
// deliberately not rejected here: they can occur in real scan data, and
// refusing to write them would make an otherwise loadable mesh unwritable.
inline void validate_soup(const TriangleSoup& soup) {
    if (soup.vertices.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        soup.faces.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::runtime_error("mesh is too large to write");
    }
    for (std::size_t vertex_index = 0; vertex_index < soup.vertices.size(); ++vertex_index) {
        const Vec3& vertex = soup.vertices[vertex_index];
        if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || !std::isfinite(vertex.z)) {
            throw std::runtime_error("vertex " + std::to_string(vertex_index) +
                                     " has a non-finite coordinate");
        }
    }
    for (std::size_t face_index = 0; face_index < soup.faces.size(); ++face_index) {
        const std::array<int, 3>& face = soup.faces[face_index];
        for (int corner = 0; corner < 3; ++corner) {
            const int index = face[static_cast<std::size_t>(corner)];
            if (index < 0 || static_cast<std::size_t>(index) >= soup.vertices.size()) {
                throw std::runtime_error("face " + std::to_string(face_index) +
                                         " has an out-of-range vertex index");
            }
        }
        if (face[0] == face[1] || face[1] == face[2] || face[2] == face[0]) {
            throw std::runtime_error("face " + std::to_string(face_index) +
                                     " is degenerate (repeated vertex index)");
        }
    }
}

// Backwards-compatible name; validate_soup() is the full check.
inline void validate_soup_indices(const TriangleSoup& soup) { validate_soup(soup); }

ImportedSoup read_stl_bytes(const std::vector<unsigned char>& data, const std::string& path);
ImportedSoup read_ply_bytes(const std::vector<unsigned char>& data, const std::string& path);
void write_stl_stream(std::ostream& out, const TriangleSoup& soup, bool ascii);
// double_precision writes binary PLY with double x/y/z properties instead of
// float; combining it with ascii throws std::runtime_error.
void write_ply_stream(std::ostream& out, const TriangleSoup& soup, bool ascii,
                      bool double_precision = false);
void write_stl_file(const std::string& path, const TriangleSoup& soup, bool ascii);
void write_ply_file(const std::string& path, const TriangleSoup& soup, bool ascii,
                    bool double_precision = false);

}  // namespace meshready
