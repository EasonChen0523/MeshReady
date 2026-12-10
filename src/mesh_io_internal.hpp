#pragma once

#include "meshready/io.hpp"

#include <limits>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {

inline void validate_soup_indices(const TriangleSoup& soup) {
    if (soup.vertices.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        soup.faces.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::runtime_error("mesh is too large to write");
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
    }
}

ImportedSoup read_stl_bytes(const std::vector<unsigned char>& data, const std::string& path);
ImportedSoup read_ply_bytes(const std::vector<unsigned char>& data, const std::string& path);
void write_stl_stream(std::ostream& out, const TriangleSoup& soup, bool ascii);
void write_ply_stream(std::ostream& out, const TriangleSoup& soup, bool ascii);
void write_stl_file(const std::string& path, const TriangleSoup& soup, bool ascii);
void write_ply_file(const std::string& path, const TriangleSoup& soup, bool ascii);

}  // namespace meshready
