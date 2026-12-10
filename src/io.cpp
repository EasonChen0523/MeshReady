#include "meshready/io.hpp"

#include "byte_io.hpp"
#include "mesh_io_internal.hpp"

#include <cctype>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {
namespace {

std::string extension_lower(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    for (char& character : extension) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return extension;
}

}  // namespace

const char* to_string(MeshFormat format) {
    switch (format) {
    case MeshFormat::StlAscii:
        return "stl_ascii";
    case MeshFormat::StlBinary:
        return "stl_binary";
    case MeshFormat::PlyAscii:
        return "ply_ascii";
    case MeshFormat::PlyBinaryLittleEndian:
        return "ply_binary_little_endian";
    }
    throw std::runtime_error("unknown mesh format");
}

bool is_stl(MeshFormat format) {
    return format == MeshFormat::StlAscii || format == MeshFormat::StlBinary;
}

MeshFormat format_from_path(const std::string& path, bool ascii) {
    const std::string extension = extension_lower(path);
    if (extension == ".stl") {
        return ascii ? MeshFormat::StlAscii : MeshFormat::StlBinary;
    }
    if (extension == ".ply") {
        return ascii ? MeshFormat::PlyAscii : MeshFormat::PlyBinaryLittleEndian;
    }
    throw std::runtime_error("unsupported mesh extension (expected .stl or .ply): " + path);
}

ImportedSoup read_mesh(const std::string& path) {
    const std::string extension = extension_lower(path);
    const std::vector<unsigned char> data = byteio::read_file(path);
    if (extension == ".stl") {
        return read_stl_bytes(data, path);
    }
    if (extension == ".ply") {
        return read_ply_bytes(data, path);
    }
    throw std::runtime_error("unsupported mesh extension (expected .stl or .ply): " + path);
}

void write_mesh(const std::string& path, const TriangleSoup& soup, MeshFormat format) {
    switch (format) {
    case MeshFormat::StlAscii:
        write_stl_file(path, soup, true);
        return;
    case MeshFormat::StlBinary:
        write_stl_file(path, soup, false);
        return;
    case MeshFormat::PlyAscii:
        write_ply_file(path, soup, true);
        return;
    case MeshFormat::PlyBinaryLittleEndian:
        write_ply_file(path, soup, false);
        return;
    }
    throw std::runtime_error("unknown mesh format");
}

LoadedMesh load_mesh(const std::string& path) {
    ImportedSoup imported = read_mesh(path);
    LoadedMesh loaded;
    loaded.format = imported.format;
    loaded.mesh = HalfedgeMesh::from_soup(imported.soup, is_stl(imported.format));
    return loaded;
}

}  // namespace meshready
