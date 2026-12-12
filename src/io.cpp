#include "meshready/io.hpp"

#include "byte_io.hpp"
#include "mesh_io_internal.hpp"

#include <cctype>
#include <filesystem>
#include <ostream>
#include <stdexcept>
#include <streambuf>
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
    case MeshFormat::PlyBinaryLittleEndianDouble:
        return "ply_binary_little_endian_double";
    }
    throw std::runtime_error("unknown mesh format");
}

bool is_stl(MeshFormat format) {
    return format == MeshFormat::StlAscii || format == MeshFormat::StlBinary;
}

MeshFormat format_from_path(const std::string& path, bool ascii, bool double_precision) {
    const std::string extension = extension_lower(path);
    if (extension == ".stl") {
        if (double_precision) {
            throw std::runtime_error(
                "--double is only supported for binary PLY output (not STL): " + path);
        }
        return ascii ? MeshFormat::StlAscii : MeshFormat::StlBinary;
    }
    if (extension == ".ply") {
        if (double_precision && ascii) {
            throw std::runtime_error(
                "--double is only supported for binary PLY output (not ASCII PLY): " + path);
        }
        if (double_precision) {
            return MeshFormat::PlyBinaryLittleEndianDouble;
        }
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
    case MeshFormat::PlyBinaryLittleEndianDouble:
        write_ply_file(path, soup, false, true);
        return;
    }
    throw std::runtime_error("unknown mesh format");
}

namespace {

LoadedMesh mesh_from_imported(ImportedSoup imported) {
    LoadedMesh loaded;
    loaded.format = imported.format;
    loaded.double_precision_input = imported.double_precision_input;
    loaded.mesh = HalfedgeMesh::from_soup(imported.soup, is_stl(imported.format));
    return loaded;
}

}  // namespace

LoadedMesh load_mesh(const std::string& path) {
    return mesh_from_imported(read_mesh(path));
}

LoadedMesh load_mesh_bytes(const std::vector<unsigned char>& data, const std::string& name) {
    const std::string extension = extension_lower(name);
    if (extension == ".stl") {
        return mesh_from_imported(read_stl_bytes(data, name));
    }
    if (extension == ".ply") {
        return mesh_from_imported(read_ply_bytes(data, name));
    }
    throw std::runtime_error("unsupported mesh extension (expected .stl or .ply): " + name);
}

namespace {

// streambuf that appends straight into the result vector, so
// write_mesh_bytes() holds one copy of the file instead of an ostringstream
// string plus a vector copy of it.
class VectorStreamBuf : public std::streambuf {
public:
    explicit VectorStreamBuf(std::vector<unsigned char>& out) : out_(out) {}

protected:
    int_type overflow(int_type character) override {
        if (!traits_type::eq_int_type(character, traits_type::eof())) {
            out_.push_back(static_cast<unsigned char>(traits_type::to_char_type(character)));
        }
        return character;
    }

    std::streamsize xsputn(const char* text, std::streamsize count) override {
        const unsigned char* bytes = reinterpret_cast<const unsigned char*>(text);
        out_.insert(out_.end(), bytes, bytes + static_cast<std::size_t>(count));
        return count;
    }

private:
    std::vector<unsigned char>& out_;
};

// Rough output size, used only to reserve the result vector once.
std::size_t estimated_output_bytes(const TriangleSoup& soup, MeshFormat format) {
    const std::size_t vertices = soup.vertices.size();
    const std::size_t faces = soup.faces.size();
    const std::size_t added = soup.face_added.empty() ? 0 : 1;
    switch (format) {
    case MeshFormat::StlBinary:
        return 84 + faces * 50;
    case MeshFormat::PlyBinaryLittleEndian:
        return 256 + vertices * 12 + faces * (13 + added);
    case MeshFormat::PlyBinaryLittleEndianDouble:
        return 256 + vertices * 24 + faces * (13 + added);
    case MeshFormat::StlAscii:
    case MeshFormat::PlyAscii:
        return 256 + vertices * 64 + faces * 48;
    }
    return 256;
}

}  // namespace

std::vector<unsigned char> write_mesh_bytes(const TriangleSoup& soup, MeshFormat format) {
    std::vector<unsigned char> bytes;
    bytes.reserve(estimated_output_bytes(soup, format));
    VectorStreamBuf buffer(bytes);
    std::ostream out(&buffer);
    switch (format) {
    case MeshFormat::StlAscii:
        write_stl_stream(out, soup, true);
        break;
    case MeshFormat::StlBinary:
        write_stl_stream(out, soup, false);
        break;
    case MeshFormat::PlyAscii:
        write_ply_stream(out, soup, true);
        break;
    case MeshFormat::PlyBinaryLittleEndian:
        write_ply_stream(out, soup, false);
        break;
    case MeshFormat::PlyBinaryLittleEndianDouble:
        write_ply_stream(out, soup, false, true);
        break;
    }
    out.flush();
    if (!out) {
        throw std::runtime_error("failed to write mesh bytes");
    }
    return bytes;
}

}  // namespace meshready
