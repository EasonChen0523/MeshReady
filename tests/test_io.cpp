#include "check.hpp"
#include "synthetic.hpp"

#include "meshready/halfedge_mesh.hpp"
#include "meshready/io.hpp"
#include "meshready/report.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using meshready::HalfedgeMesh;
using meshready::MeshFormat;
using meshready::TriangleSoup;

const fs::path kDir = fs::temp_directory_path() / "meshready-skeleton-tests";

void expect_same_corners(const TriangleSoup& original, const TriangleSoup& round_trip) {
    EXPECT_EQ(original.faces.size(), round_trip.faces.size());
    if (original.faces.size() != round_trip.faces.size()) {
        return;
    }
    for (std::size_t face = 0; face < original.faces.size(); ++face) {
        for (int corner = 0; corner < 3; ++corner) {
            const meshready::Vec3 left =
                original.vertices[static_cast<std::size_t>(original.faces[face][static_cast<std::size_t>(corner)])];
            const meshready::Vec3 right = round_trip.vertices[static_cast<std::size_t>(
                round_trip.faces[face][static_cast<std::size_t>(corner)])];
            EXPECT_EQ(left.x, right.x);
            EXPECT_EQ(left.y, right.y);
            EXPECT_EQ(left.z, right.z);
        }
    }
}

void round_trip(const TriangleSoup& soup, MeshFormat format, const fs::path& path) {
    const bool weld = meshready::is_stl(format);
    const auto expected = HalfedgeMesh::from_soup(soup, weld).stats();
    meshready::write_mesh(path.string(), soup, format);
    const meshready::ImportedSoup imported = meshready::read_mesh(path.string());
    EXPECT(imported.format == format);
    const HalfedgeMesh mesh = HalfedgeMesh::from_soup(imported.soup, weld);
    EXPECT(mesh.stats() == expected);
    expect_same_corners(soup, mesh.to_soup());
    if (!weld) {
        EXPECT(imported.soup.vertices == soup.vertices);
        EXPECT(imported.soup.faces == soup.faces);
    }
}

void test_round_trips() {
    fs::create_directories(kDir);
    const TriangleSoup meshes[] = {make_tetrahedron(), make_open_cube(), make_nonmanifold_fan()};
    const char* names[] = {"tetra", "open_cube", "fan"};
    const MeshFormat formats[] = {MeshFormat::StlAscii, MeshFormat::StlBinary, MeshFormat::PlyAscii,
                                  MeshFormat::PlyBinaryLittleEndian};
    const char* suffixes[] = {"stl_ascii.stl", "stl_binary.stl", "ply_ascii.ply", "ply_binary.ply"};
    for (int mesh_index = 0; mesh_index < 3; ++mesh_index) {
        for (int format_index = 0; format_index < 4; ++format_index) {
            const fs::path path =
                kDir / (std::string(names[mesh_index]) + "_" + suffixes[format_index]);
            round_trip(meshes[mesh_index], formats[format_index], path);
        }
    }

    TriangleSoup duplicated;
    const TriangleSoup tetra = make_tetrahedron();
    for (const std::array<int, 3>& face : tetra.faces) {
        const int base = static_cast<int>(duplicated.vertices.size());
        for (int corner = 0; corner < 3; ++corner) {
            duplicated.vertices.push_back(
                tetra.vertices[static_cast<std::size_t>(face[static_cast<std::size_t>(corner)])]);
        }
        duplicated.faces.push_back({base, base + 1, base + 2});
    }
    round_trip(duplicated, MeshFormat::StlBinary, kDir / "duplicated_tetra.stl");
    round_trip(TriangleSoup{}, MeshFormat::StlAscii, kDir / "empty.stl");
    round_trip(TriangleSoup{}, MeshFormat::PlyBinaryLittleEndian, kDir / "empty.ply");
}

void test_stl_corner_duplication() {
    const std::string path = std::string(MESHREADY_SOURCE_DIR) + "/data/synthetic/tetrahedron.stl";
    const meshready::ImportedSoup raw = meshready::read_mesh(path);
    EXPECT(raw.format == MeshFormat::StlAscii);
    EXPECT_EQ(raw.soup.vertices.size(), std::size_t{12});
    EXPECT_EQ(raw.soup.faces.size(), std::size_t{4});
    const HalfedgeMesh welded = HalfedgeMesh::from_soup(raw.soup, true);
    EXPECT_EQ(welded.vertex_count(), 4);
    EXPECT_EQ(welded.non_manifold_edge_count(), 0);
}

void append_u16(std::vector<unsigned char>& out, std::uint16_t value) {
    out.push_back(static_cast<unsigned char>(value & 0xffu));
    out.push_back(static_cast<unsigned char>((value >> 8) & 0xffu));
}

void append_u32(std::vector<unsigned char>& out, std::uint32_t value) {
    out.push_back(static_cast<unsigned char>(value & 0xffu));
    out.push_back(static_cast<unsigned char>((value >> 8) & 0xffu));
    out.push_back(static_cast<unsigned char>((value >> 16) & 0xffu));
    out.push_back(static_cast<unsigned char>((value >> 24) & 0xffu));
}

void append_f32(std::vector<unsigned char>& out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    append_u32(out, bits);
}

void append_f64(std::vector<unsigned char>& out, double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int byte = 0; byte < 8; ++byte) {
        out.push_back(static_cast<unsigned char>((bits >> (8 * byte)) & 0xffu));
    }
}

void write_bytes(const fs::path& path, const std::vector<unsigned char>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void test_binary_stl_with_solid_header() {
    std::vector<unsigned char> bytes(80, 0);
    const char label[] = "solid";
    std::memcpy(bytes.data(), label, sizeof(label) - 1);
    append_u32(bytes, 1);
    for (int component = 0; component < 3; ++component) {
        append_f32(bytes, 0.f);
    }
    const float corners[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    for (float value : corners) {
        append_f32(bytes, value);
    }
    append_u16(bytes, 0);
    const fs::path path = kDir / "solid_header.stl";
    write_bytes(path, bytes);

    const meshready::ImportedSoup imported = meshready::read_mesh(path.string());
    EXPECT(imported.format == MeshFormat::StlBinary);
    EXPECT_EQ(imported.soup.faces.size(), std::size_t{1});
    const HalfedgeMesh mesh = HalfedgeMesh::from_soup(imported.soup, true);
    EXPECT_EQ(mesh.vertex_count(), 3);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);
}

// Faces of an ASCII STL given as text, loaded through the public
// in-memory loader (which welds STL corners by exact position).
int ascii_stl_faces(const std::string& text, MeshFormat* format = nullptr) {
    const std::vector<unsigned char> bytes(text.begin(), text.end());
    const meshready::LoadedMesh loaded = meshready::load_mesh_bytes(bytes, "text.stl");
    if (format != nullptr) {
        *format = loaded.format;
    }
    return loaded.mesh.face_count();
}

bool ascii_stl_throws(const std::string& text, const std::string& expected) {
    try {
        (void)ascii_stl_faces(text);
    } catch (const std::runtime_error& error) {
        return std::string(error.what()).find(expected) != std::string::npos;
    }
    return false;
}

void test_ascii_stl_grammar() {
    const std::string facet_a =
        "facet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\n"
        "endloop\nendfacet\n";
    const std::string facet_b =
        "facet normal 0 0 1\nouter loop\nvertex 5 0 0\nvertex 6 0 0\nvertex 5 1 0\n"
        "endloop\nendfacet\n";

    // Several solids in one file: every solid's facets are read. This used
    // to stop at the first endsolid and silently drop the rest.
    MeshFormat format = MeshFormat::StlBinary;
    EXPECT_EQ(ascii_stl_faces("solid first part\n" + facet_a +
                                  "endsolid first part\nsolid second\n" + facet_b +
                                  "endsolid second\n",
                              &format),
              2);
    EXPECT(format == MeshFormat::StlAscii);

    // Multi-word names, an unnamed solid, and a missing final endsolid.
    EXPECT_EQ(ascii_stl_faces("solid My Part v2\n" + facet_a + "endsolid My Part v2\n"), 1);
    EXPECT_EQ(ascii_stl_faces("solid\n" + facet_a + "endsolid\n"), 1);
    EXPECT_EQ(ascii_stl_faces("solid x\n" + facet_a), 1);

    // A whole file on one line: the name stops at the first keyword.
    std::string one_line = "solid x " + facet_a + "endsolid x";
    std::replace(one_line.begin(), one_line.end(), '\n', ' ');
    EXPECT_EQ(ascii_stl_faces(one_line), 1);

    // An empty solid is valid: it is what the writer produces for an empty
    // mesh.
    EXPECT_EQ(ascii_stl_faces("solid meshready\nendsolid meshready\n"), 0);

    // Text that only starts with "solid" is an error, not an empty mesh.
    EXPECT(ascii_stl_throws("solid x\n garbage tokens here\n",
                            "expected 'facet' or 'endsolid', found 'garbage' on line 2"));
    EXPECT(ascii_stl_throws("solid x\n" + facet_a + "junk\nendsolid x\n",
                            "found 'junk' on line 9"));
    EXPECT(ascii_stl_throws("solid a\nendsolid a\nhello\n",
                            "expected 'solid' after 'endsolid', found 'hello' on line 3"));
}

void test_ply_details() {
    const fs::path extra = kDir / "extra_property.ply";
    {
        std::ofstream out(extra);
        out << "ply\n"
               "format ascii 1.0\n"
               "comment extra vertex property\n"
               "element vertex 3\n"
               "property float x\n"
               "property float y\n"
               "property float z\n"
               "property float quality\n"
               "element face 1\n"
               "property list uchar int vertex_indices\n"
               "end_header\n"
               "0 0 0 0.5\n"
               "1 0 0 0.25\n"
               "0 1 0 1\n"
               "3 0 1 2\n";
    }
    const meshready::ImportedSoup imported = meshready::read_mesh(extra.string());
    EXPECT(imported.format == MeshFormat::PlyAscii);
    EXPECT_EQ(imported.soup.vertices.size(), std::size_t{3});
    EXPECT_EQ(imported.soup.vertices[0].x, 0.0);
    EXPECT_EQ(imported.soup.vertices[1].x, 1.0);
    EXPECT((imported.soup.faces[0] == std::array<int, 3>{0, 1, 2}));
    const HalfedgeMesh mesh = HalfedgeMesh::from_soup(imported.soup, false);
    EXPECT_EQ(mesh.vertex_count(), 3);
    EXPECT_EQ(mesh.boundary_loop_count(), 1);

    const fs::path quad = kDir / "quad.ply";
    {
        std::ofstream out(quad);
        out << "ply\nformat ascii 1.0\nelement vertex 4\n"
               "property float x\nproperty float y\nproperty float z\n"
               "element face 1\nproperty list uchar int vertex_indices\n"
               "end_header\n0 0 0\n1 0 0\n1 1 0\n0 1 0\n4 0 1 2 3\n";
    }
    bool rejected_quad = false;
    try {
        (void)meshready::read_mesh(quad.string());
    } catch (const std::runtime_error&) {
        rejected_quad = true;
    }
    EXPECT(rejected_quad);

    std::string header =
        "ply\nformat binary_little_endian 1.0\nelement vertex 3\n"
        "property double x\nproperty double y\nproperty double z\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n";
    std::vector<unsigned char> binary(header.begin(), header.end());
    const double coordinates[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    for (double value : coordinates) {
        append_f64(binary, value);
    }
    binary.push_back(3);
    append_u32(binary, 0);
    append_u32(binary, 1);
    append_u32(binary, 2);
    const fs::path binary_path = kDir / "double_binary.ply";
    write_bytes(binary_path, binary);
    const meshready::ImportedSoup doubles = meshready::read_mesh(binary_path.string());
    EXPECT(doubles.format == MeshFormat::PlyBinaryLittleEndianDouble);
    EXPECT(doubles.double_precision_input);
    EXPECT_EQ(doubles.soup.vertices.size(), std::size_t{3});
    EXPECT_EQ(doubles.soup.vertices[1].x, 1.0);
    EXPECT_EQ(doubles.soup.vertices[2].y, 1.0);
    EXPECT((doubles.soup.faces[0] == std::array<int, 3>{0, 1, 2}));
}

std::string read_file_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void expect_added(const std::vector<unsigned char>& got, const std::vector<unsigned char>& expected) {
    EXPECT_EQ(got.size(), expected.size());
    const std::size_t count = std::min(got.size(), expected.size());
    for (std::size_t index = 0; index < count; ++index) {
        EXPECT_EQ(static_cast<int>(got[index]), static_cast<int>(expected[index]));
    }
}

void test_ply_added_face_property() {
    fs::create_directories(kDir);
    const std::vector<unsigned char> flags{0, 1, 0, 1};
    TriangleSoup marked = make_tetrahedron();
    marked.face_added = flags;

    const MeshFormat formats[] = {MeshFormat::PlyAscii, MeshFormat::PlyBinaryLittleEndian};
    const char* names[] = {"added_ascii.ply", "added_binary.ply"};
    for (int index = 0; index < 2; ++index) {
        const fs::path path = kDir / names[index];
        meshready::write_mesh(path.string(), marked, formats[index]);
        const meshready::ImportedSoup imported = meshready::read_mesh(path.string());
        EXPECT(imported.format == formats[index]);
        EXPECT(imported.soup.vertices == marked.vertices);
        EXPECT(imported.soup.faces == marked.faces);
        expect_added(imported.soup.face_added, flags);
        const HalfedgeMesh mesh = HalfedgeMesh::from_soup(imported.soup, false);
        EXPECT_EQ(mesh.face_count(), 4);
        EXPECT_EQ(mesh.vertex_count(), 4);
    }

    const fs::path plain_path = kDir / "plain_ascii.ply";
    const fs::path plain_again = kDir / "plain_ascii_again.ply";
    const TriangleSoup plain = make_tetrahedron();
    meshready::write_mesh(plain_path.string(), plain, MeshFormat::PlyAscii);
    meshready::write_mesh(plain_again.string(), plain, MeshFormat::PlyAscii);
    const std::string plain_text = read_file_text(plain_path);
    EXPECT(plain_text == read_file_text(plain_again));
    EXPECT(plain_text.find("added") == std::string::npos);
    EXPECT(plain_text.find("property list uchar int vertex_indices") != std::string::npos);
    const meshready::ImportedSoup plain_read = meshready::read_mesh(plain_path.string());
    EXPECT(plain_read.soup.face_added.empty());
    EXPECT(plain_read.soup.faces == plain.faces);

    const std::string marked_text = read_file_text(kDir / "added_ascii.ply");
    EXPECT(marked_text.find("property uchar added") != std::string::npos);
    EXPECT(marked_text.find("3 0 2 1 0\n") != std::string::npos);
    EXPECT(marked_text.find("3 0 1 3 1\n") != std::string::npos);
    EXPECT(marked_text.find("3 0 3 2 0\n") != std::string::npos);
    EXPECT(marked_text.find("3 1 2 3 1\n") != std::string::npos);

    TriangleSoup with_flags = plain;
    with_flags.face_added = flags;
    const fs::path stl_plain = kDir / "added_ignored_plain.stl";
    const fs::path stl_flags = kDir / "added_ignored_flags.stl";
    const fs::path stl_plain_bin = kDir / "added_ignored_plain_bin.stl";
    const fs::path stl_flags_bin = kDir / "added_ignored_flags_bin.stl";
    meshready::write_mesh(stl_plain.string(), plain, MeshFormat::StlAscii);
    meshready::write_mesh(stl_flags.string(), with_flags, MeshFormat::StlAscii);
    meshready::write_mesh(stl_plain_bin.string(), plain, MeshFormat::StlBinary);
    meshready::write_mesh(stl_flags_bin.string(), with_flags, MeshFormat::StlBinary);
    EXPECT(read_file_text(stl_plain) == read_file_text(stl_flags));
    EXPECT(read_file_text(stl_plain_bin) == read_file_text(stl_flags_bin));
    EXPECT(read_file_text(stl_plain).find("added") == std::string::npos);
    const meshready::ImportedSoup stl_read = meshready::read_mesh(stl_flags.string());
    EXPECT(stl_read.soup.face_added.empty());
    EXPECT_EQ(stl_read.soup.faces.size(), std::size_t{4});

    TriangleSoup mismatched = make_single_triangle();
    mismatched.face_added = {0, 1};
    bool mismatched_threw = false;
    try {
        meshready::write_mesh((kDir / "mismatched.ply").string(), mismatched, MeshFormat::PlyAscii);
    } catch (const std::runtime_error& error) {
        mismatched_threw = std::string(error.what()).find("do not match") != std::string::npos;
    }
    EXPECT(mismatched_threw);

    const fs::path added_first = kDir / "added_before_indices.ply";
    {
        std::ofstream out(added_first);
        out << "ply\nformat ascii 1.0\n"
               "element vertex 3\n"
               "property float x\nproperty float y\nproperty float z\n"
               "element face 2\n"
               "property uchar added\n"
               "property list uchar int vertex_indices\n"
               "end_header\n"
               "0 0 0\n1 0 0\n0 1 0\n"
               "0 3 0 1 2\n"
               "1 3 0 2 1\n";
    }
    const meshready::ImportedSoup first = meshready::read_mesh(added_first.string());
    EXPECT((first.soup.faces[0] == std::array<int, 3>{0, 1, 2}));
    EXPECT((first.soup.faces[1] == std::array<int, 3>{0, 2, 1}));
    expect_added(first.soup.face_added, {0, 1});

    const fs::path quality = kDir / "face_quality.ply";
    {
        std::ofstream out(quality);
        out << "ply\nformat ascii 1.0\n"
               "element vertex 3\n"
               "property float x\nproperty float y\nproperty float z\n"
               "element face 1\n"
               "property list uchar int vertex_indices\n"
               "property uchar quality\n"
               "end_header\n"
               "0 0 0\n1 0 0\n0 1 0\n"
               "3 0 1 2 5\n";
    }
    const meshready::ImportedSoup quality_read = meshready::read_mesh(quality.string());
    EXPECT(quality_read.soup.face_added.empty());
    EXPECT((quality_read.soup.faces[0] == std::array<int, 3>{0, 1, 2}));

    const fs::path float_added = kDir / "float_added.ply";
    {
        std::ofstream out(float_added);
        out << "ply\nformat ascii 1.0\n"
               "element vertex 3\n"
               "property float x\nproperty float y\nproperty float z\n"
               "element face 1\n"
               "property float added\n"
               "property list uchar int vertex_indices\n"
               "end_header\n"
               "0 0 0\n1 0 0\n0 1 0\n"
               "0.5 3 0 1 2\n";
    }
    const meshready::ImportedSoup float_read = meshready::read_mesh(float_added.string());
    EXPECT(float_read.soup.face_added.empty());
    EXPECT((float_read.soup.faces[0] == std::array<int, 3>{0, 1, 2}));

    const int bad_values[] = {300, -1};
    for (int bad : bad_values) {
        const fs::path path = kDir / ("added_bad_" + std::to_string(bad) + ".ply");
        {
            std::ofstream out(path);
            out << "ply\nformat ascii 1.0\n"
                   "element vertex 3\n"
                   "property float x\nproperty float y\nproperty float z\n"
                   "element face 1\n"
                   "property list uchar int vertex_indices\n"
                   "property int added\n"
                   "end_header\n"
                   "0 0 0\n1 0 0\n0 1 0\n"
                   "3 0 1 2 " << bad << "\n";
        }
        bool rejected = false;
        try {
            (void)meshready::read_mesh(path.string());
        } catch (const std::runtime_error& error) {
            rejected = std::string(error.what()).find("out of range") != std::string::npos;
        }
        EXPECT(rejected);
    }

    std::string header =
        "ply\nformat binary_little_endian 1.0\nelement vertex 3\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\n"
        "property uchar quality\nproperty uchar added\nend_header\n";
    std::vector<unsigned char> binary(header.begin(), header.end());
    const float coordinates[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    for (float value : coordinates) {
        append_f32(binary, value);
    }
    binary.push_back(3);
    append_u32(binary, 0);
    append_u32(binary, 1);
    append_u32(binary, 2);
    binary.push_back(7);
    binary.push_back(1);
    const fs::path binary_path = kDir / "added_after_quality.ply";
    write_bytes(binary_path, binary);
    const meshready::ImportedSoup binary_read = meshready::read_mesh(binary_path.string());
    EXPECT(binary_read.format == MeshFormat::PlyBinaryLittleEndian);
    EXPECT_EQ(binary_read.soup.vertices[1].x, 1.0);
    EXPECT((binary_read.soup.faces[0] == std::array<int, 3>{0, 1, 2}));
    expect_added(binary_read.soup.face_added, {1});
}

void test_viewer_demo_marks_new_faces() {
    const std::string dir = std::string(MESHREADY_SOURCE_DIR) + "/viewer/demo/";
    const meshready::ImportedSoup before = meshready::read_mesh(dir + "before.ply");
    const meshready::ImportedSoup after = meshready::read_mesh(dir + "after.ply");
    EXPECT(before.format == MeshFormat::PlyAscii);
    EXPECT(after.format == MeshFormat::PlyAscii);
    EXPECT(before.soup.face_added.empty());
    EXPECT_EQ(after.soup.face_added.size(), after.soup.faces.size());
    EXPECT(after.soup.vertices == before.soup.vertices);
    EXPECT(after.soup.faces.size() > before.soup.faces.size());
    for (std::size_t index = 0; index < before.soup.faces.size(); ++index) {
        EXPECT(after.soup.faces[index] == before.soup.faces[index]);
        EXPECT_EQ(static_cast<int>(after.soup.face_added[index]), 0);
    }
    for (std::size_t index = before.soup.faces.size(); index < after.soup.faces.size(); ++index) {
        EXPECT_EQ(static_cast<int>(after.soup.face_added[index]), 1);
    }
    const HalfedgeMesh before_mesh = HalfedgeMesh::from_soup(before.soup, false);
    const HalfedgeMesh after_mesh = HalfedgeMesh::from_soup(after.soup, false);
    EXPECT(after_mesh.boundary_loop_count() >= 1);
    EXPECT(after_mesh.boundary_loop_count() < before_mesh.boundary_loop_count());
    EXPECT_EQ(after_mesh.non_manifold_edge_count(), 0);
    EXPECT_EQ(after_mesh.face_count() - before_mesh.face_count(),
              static_cast<int>(after.soup.faces.size() - before.soup.faces.size()));

    std::ifstream report(dir + "report.json");
    std::stringstream buffer;
    buffer << report.rdbuf();
    const std::string text = buffer.str();
    EXPECT(text.find("\"faces_added\": 3") != std::string::npos);
    EXPECT(text.find("\"holes_filled\": 2") != std::string::npos);
    EXPECT(text.find("\"largest_boundary_preserved\": true") != std::string::npos);
    EXPECT(text.find("\"boundary_loops\": 1") != std::string::npos);
    EXPECT(text.find("\"vertices\": 42") != std::string::npos);
    EXPECT(text.find("\"faces\": 60") != std::string::npos);
}

void test_errors_and_report() {
    fs::create_directories(kDir);
    const fs::path junk = kDir / "junk.stl";
    {
        std::ofstream out(junk);
        out << "hello";
    }
    bool truncated = false;
    try {
        (void)meshready::read_mesh(junk.string());
    } catch (const std::runtime_error&) {
        truncated = true;
    }
    EXPECT(truncated);

    bool bad_extension = false;
    try {
        (void)meshready::read_mesh((kDir / "mesh.obj").string());
    } catch (const std::runtime_error&) {
        bad_extension = true;
    }
    EXPECT(bad_extension);

    bool missing = false;
    try {
        (void)meshready::read_mesh((kDir / "no-such-file.stl").string());
    } catch (const std::runtime_error&) {
        missing = true;
    }
    EXPECT(missing);

    EXPECT(meshready::format_from_path("model.STL", false) == MeshFormat::StlBinary);
    EXPECT(meshready::format_from_path("model.ply", true) == MeshFormat::PlyAscii);

    meshready::StatsReport report;
    report.input_path = "a\"b\\c";
    report.output_path = "out.stl";
    report.input_format = "stl_ascii";
    report.output_format = "stl_binary";
    report.stats = meshready::MeshStats{4, 4, 6, 0, 1, 0};
    report.degenerate_faces_skipped = 2;
    const fs::path report_path = kDir / "report.json";
    meshready::write_stats_report(report_path.string(), report);
    std::ifstream in(report_path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    const std::string text = buffer.str();
    EXPECT(text.find("\"vertices\": 4") != std::string::npos);
    EXPECT(text.find("\"faces\": 4") != std::string::npos);
    EXPECT(text.find("\"edges\": 6") != std::string::npos);
    EXPECT(text.find("\"boundary_loops\": 0") != std::string::npos);
    EXPECT(text.find("\"components\": 1") != std::string::npos);
    EXPECT(text.find("\"non_manifold_edges\": 0") != std::string::npos);
    EXPECT(text.find("\"degenerate_faces_skipped\": 2") != std::string::npos);
    EXPECT(text.find("a\\\"b\\\\c") != std::string::npos);
    EXPECT(text.find("\"fill_small_holes\": \"off\"") != std::string::npos);
    EXPECT(text.find("\"remove_small_components\": \"off\"") != std::string::npos);
    EXPECT(text.find("\"fix_non_manifold\": \"off\"") != std::string::npos);
    EXPECT(meshready::stats_report_json(report) == text);
}

std::vector<unsigned char> read_all_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    EXPECT(static_cast<bool>(in));
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(in),
                                      std::istreambuf_iterator<char>());
}

void test_memory_bytes_match_files() {
    fs::create_directories(kDir);
    TriangleSoup soup = make_tetrahedron();
    soup.face_added.assign(soup.faces.size(), 0);
    soup.face_added.back() = 1;
    const MeshFormat formats[] = {MeshFormat::StlAscii, MeshFormat::StlBinary, MeshFormat::PlyAscii,
                                  MeshFormat::PlyBinaryLittleEndian};
    const char* names[] = {"mem.stl", "mem_bin.stl", "mem.ply", "mem_bin.ply"};
    for (int index = 0; index < 4; ++index) {
        const fs::path path = kDir / names[index];
        meshready::write_mesh(path.string(), soup, formats[index]);
        const std::vector<unsigned char> from_file = read_all_bytes(path);
        const std::vector<unsigned char> from_memory = meshready::write_mesh_bytes(soup, formats[index]);
        EXPECT_EQ(from_memory.size(), from_file.size());
        EXPECT(from_memory == from_file);
        const meshready::LoadedMesh from_path = meshready::load_mesh(path.string());
        const meshready::LoadedMesh from_bytes = meshready::load_mesh_bytes(from_memory, names[index]);
        EXPECT(from_path.format == from_bytes.format);
        EXPECT(from_path.mesh.stats() == from_bytes.mesh.stats());
    }

    bool bad_extension = false;
    try {
        (void)meshready::load_mesh_bytes(std::vector<unsigned char>{1, 2, 3}, "mesh.obj");
    } catch (const std::runtime_error&) {
        bad_extension = true;
    }
    EXPECT(bad_extension);
}

void test_ply_huge_element_counts_are_rejected() {
    // A header that claims billions of vertices in a file of a few hundred
    // bytes must fail with a clear error, not try to reserve gigabytes.
    const std::string ascii_text =
        "ply\nformat ascii 1.0\nelement vertex 2147483647\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\n"
        "end_header\n0 0 0\n";
    const fs::path ascii_path = kDir / "huge_ascii.ply";
    {
        std::ofstream out(ascii_path, std::ios::binary);
        out << ascii_text;
    }
    bool rejected_ascii = false;
    try {
        (void)meshready::read_mesh(ascii_path.string());
    } catch (const std::runtime_error& error) {
        rejected_ascii = std::string(error.what()).find("too large for the file size") !=
                         std::string::npos;
    }
    EXPECT(rejected_ascii);

    std::string binary_header =
        "ply\nformat binary_little_endian 1.0\nelement vertex 2147483647\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\n"
        "end_header\n";
    std::vector<unsigned char> binary(binary_header.begin(), binary_header.end());
    for (int index = 0; index < 12; ++index) {
        binary.push_back(0);
    }
    const fs::path binary_path = kDir / "huge_binary.ply";
    write_bytes(binary_path, binary);
    bool rejected_binary = false;
    try {
        (void)meshready::read_mesh(binary_path.string());
    } catch (const std::runtime_error& error) {
        rejected_binary = std::string(error.what()).find("too large for the file size") !=
                          std::string::npos;
    }
    EXPECT(rejected_binary);
}


// ---- P1-9: malformed inputs, double precision, write rejection ----

bool load_bytes_throws(const std::vector<unsigned char>& bytes, const char* name) {
    try {
        (void)meshready::load_mesh_bytes(bytes, name);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

std::vector<unsigned char> text_bytes(const std::string& text) {
    return std::vector<unsigned char>(text.begin(), text.end());
}

// A binary STL with the given 80-byte header label, a declared triangle
// count, and that many one-triangle records actually present. Declared and
// present counts differ in the mismatch cases.
std::vector<unsigned char> make_binary_stl(const char* label, std::uint32_t declared,
                                           int records) {
    std::vector<unsigned char> bytes(80, 0);
    const std::size_t label_size = std::strlen(label);
    std::memcpy(bytes.data(), label, std::min(label_size, std::size_t{80}));
    append_u32(bytes, declared);
    for (int record = 0; record < records; ++record) {
        for (int component = 0; component < 3; ++component) {
            append_f32(bytes, 0.f);
        }
        const float corners[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        for (float value : corners) {
            append_f32(bytes, value);
        }
        append_u16(bytes, 0);
    }
    return bytes;
}

void test_malformed_binary_stl() {
    // Truncated: the header declares two triangles, one record is present.
    EXPECT(load_bytes_throws(make_binary_stl("", 2, 1), "truncated.stl"));
    // Header count vs file size mismatch: five declared, one present.
    EXPECT(load_bytes_throws(make_binary_stl("", 5, 1), "count_mismatch.stl"));
    // A record the header does not declare is trailing data, not a mesh.
    EXPECT(load_bytes_throws(make_binary_stl("", 0, 1), "undeclared_record.stl"));
    // Trailing bytes after an otherwise valid file are an error.
    std::vector<unsigned char> trailing = make_binary_stl("", 1, 1);
    trailing.push_back(0x7f);
    EXPECT(load_bytes_throws(trailing, "trailing.stl"));
    // Cut off in the middle of the only record.
    std::vector<unsigned char> cut = make_binary_stl("", 1, 1);
    cut.resize(cut.size() - 10);
    EXPECT(load_bytes_throws(cut, "cut.stl"));

    // An 80-byte header that happens to contain ASCII keywords still parses
    // as binary when the size matches the declared count exactly: size,
    // not keywords, decides.
    const std::vector<unsigned char> facet_header =
        make_binary_stl("solid facet normal 0 0 0 endsolid", 1, 1);
    const meshready::LoadedMesh loaded =
        meshready::load_mesh_bytes(facet_header, "facet_header.stl");
    EXPECT(loaded.format == MeshFormat::StlBinary);
    EXPECT(!loaded.double_precision_input);
    EXPECT_EQ(loaded.mesh.face_count(), 1);
    EXPECT_EQ(loaded.mesh.vertex_count(), 3);
}

void test_malformed_ply() {
    const std::string binary_header =
        "ply\nformat binary_little_endian 1.0\nelement vertex 3\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n";
    const auto binary_body = [](int vertex_floats, int faces) {
        std::vector<unsigned char> body;
        const float coordinates[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        for (int index = 0; index < vertex_floats; ++index) {
            append_f32(body, coordinates[index % 9]);
        }
        for (int face = 0; face < faces; ++face) {
            body.push_back(3);
            append_u32(body, 0);
            append_u32(body, 1);
            append_u32(body, 2);
        }
        return body;
    };
    const auto join = [](const std::string& header, const std::vector<unsigned char>& body) {
        std::vector<unsigned char> bytes(header.begin(), header.end());
        bytes.insert(bytes.end(), body.begin(), body.end());
        return bytes;
    };

    // Truncated binary PLY: three vertices declared, five floats present.
    EXPECT(load_bytes_throws(join(binary_header, binary_body(5, 0)), "truncated.ply"));
    // Header count vs body mismatch: one face declared in the header text
    // above, but use a two-face header with only one face in the body.
    std::string two_face_header = binary_header;
    const std::size_t face_at = two_face_header.find("element face 1");
    two_face_header.replace(face_at, std::string("element face 1").size(), "element face 2");
    EXPECT(load_bytes_throws(join(two_face_header, binary_body(9, 1)), "face_count.ply"));
    // Trailing bytes after a valid binary PLY are an error.
    std::vector<unsigned char> trailing = join(binary_header, binary_body(9, 1));
    trailing.push_back(0x7f);
    EXPECT(load_bytes_throws(trailing, "trailing.ply"));
    // Trailing tokens after a valid ASCII PLY are an error too.
    const std::string ascii_ply =
        "ply\nformat ascii 1.0\nelement vertex 3\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
        "0 0 0\n1 0 0\n0 1 0\n3 0 1 2\n";
    EXPECT(load_bytes_throws(text_bytes(ascii_ply + "99\n"), "trailing_ascii.ply"));
    // ASCII body shorter than the header counts.
    EXPECT(load_bytes_throws(
        text_bytes("ply\nformat ascii 1.0\nelement vertex 3\n"
                   "property float x\nproperty float y\nproperty float z\n"
                   "element face 1\nproperty list uchar int vertex_indices\n"
                   "end_header\n0 0 0\n1 0 0\n"),
        "short_ascii.ply"));

    // A duplicated x property is an error, not a silent overwrite.
    EXPECT(load_bytes_throws(
        text_bytes("ply\nformat ascii 1.0\nelement vertex 3\n"
                   "property float x\nproperty float x\n"
                   "property float y\nproperty float z\n"
                   "element face 1\nproperty list uchar int vertex_indices\n"
                   "end_header\n0 0 0 0\n1 0 0 0\n0 1 0 0\n3 0 1 2\n"),
        "duplicate_x.ply"));

    // An unknown element between vertex and face is skipped, scalar
    // properties and all, in ASCII...
    const meshready::LoadedMesh with_edge = meshready::load_mesh_bytes(
        text_bytes("ply\nformat ascii 1.0\nelement vertex 3\n"
                   "property float x\nproperty float y\nproperty float z\n"
                   "element edge 2\n"
                   "property int vertex1\nproperty int vertex2\n"
                   "element face 1\nproperty list uchar int vertex_indices\n"
                   "end_header\n0 0 0\n1 0 0\n0 1 0\n0 1\n1 2\n3 0 1 2\n"),
        "unknown_element.ply");
    EXPECT_EQ(with_edge.mesh.face_count(), 1);
    EXPECT_EQ(with_edge.mesh.vertex_count(), 3);

    // ...and in binary. Unknown elements are skipped when their properties
    // are fixed-size scalars, which is what an edge element carries.
    const std::string edge_header =
        "ply\nformat binary_little_endian 1.0\nelement vertex 3\n"
        "property float x\nproperty float y\nproperty float z\n"
        "element edge 1\n"
        "property int vertex1\nproperty int vertex2\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n";
    std::vector<unsigned char> edge_body = binary_body(9, 0);
    append_u32(edge_body, 0);
    append_u32(edge_body, 1);
    const std::vector<unsigned char> face_body = binary_body(0, 1);
    edge_body.insert(edge_body.end(), face_body.begin(), face_body.end());
    const meshready::LoadedMesh binary_edge =
        meshready::load_mesh_bytes(join(edge_header, edge_body), "unknown_element_bin.ply");
    EXPECT_EQ(binary_edge.mesh.face_count(), 1);
    EXPECT_EQ(binary_edge.mesh.vertex_count(), 3);
}

void test_double_ply_round_trip() {
    TriangleSoup soup = make_tetrahedron();
    // Coordinates that float32 cannot represent exactly.
    soup.vertices[1].x = 1.0000000001;
    soup.vertices[2].y = 1.0 / 3.0;
    soup.vertices[3].z = 0.12345678901234567;

    const std::vector<unsigned char> bytes =
        meshready::write_mesh_bytes(soup, MeshFormat::PlyBinaryLittleEndianDouble);
    const std::string header(bytes.begin(), bytes.end());
    EXPECT(header.find("property double x") != std::string::npos);
    EXPECT(header.find("property double y") != std::string::npos);
    EXPECT(header.find("property double z") != std::string::npos);

    const meshready::LoadedMesh loaded = meshready::load_mesh_bytes(bytes, "double.ply");
    EXPECT(loaded.format == MeshFormat::PlyBinaryLittleEndianDouble);
    EXPECT(loaded.double_precision_input);
    const TriangleSoup round_trip = loaded.mesh.to_soup();
    EXPECT(round_trip.vertices == soup.vertices);
    EXPECT(round_trip.faces == soup.faces);

    // The float32 binary writer really does lose those coordinates, which
    // is why --double and the CLI downcast warning exist.
    const meshready::LoadedMesh floated = meshready::load_mesh_bytes(
        meshready::write_mesh_bytes(soup, MeshFormat::PlyBinaryLittleEndian), "float.ply");
    EXPECT(floated.format == MeshFormat::PlyBinaryLittleEndian);
    EXPECT(!floated.double_precision_input);
    EXPECT(floated.mesh.to_soup().vertices != soup.vertices);

    // An ASCII PLY with double properties is also a double-precision input.
    const meshready::LoadedMesh ascii_double = meshready::load_mesh_bytes(
        text_bytes("ply\nformat ascii 1.0\nelement vertex 3\n"
                   "property double x\nproperty double y\nproperty double z\n"
                   "element face 1\nproperty list uchar int vertex_indices\n"
                   "end_header\n0 0 0\n1.0000000001 0 0\n0 1 0\n3 0 1 2\n"),
        "ascii_double.ply");
    EXPECT(ascii_double.format == MeshFormat::PlyAscii);
    EXPECT(ascii_double.double_precision_input);
    EXPECT_EQ(ascii_double.mesh.to_soup().vertices[1].x, 1.0000000001);

    // format_from_path: --double selects the double PLY format and is
    // rejected for STL and for ASCII.
    EXPECT(meshready::format_from_path("model.ply", false, true) ==
           MeshFormat::PlyBinaryLittleEndianDouble);
    EXPECT(meshready::format_from_path("model.ply", false, false) ==
           MeshFormat::PlyBinaryLittleEndian);
    const auto format_throws = [](const char* path, bool ascii, bool dbl) {
        try {
            (void)meshready::format_from_path(path, ascii, dbl);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    EXPECT(format_throws("model.stl", false, true));
    EXPECT(format_throws("model.ply", true, true));
}

void test_write_rejects_non_finite_and_degenerate() {
    const MeshFormat formats[] = {MeshFormat::StlAscii, MeshFormat::StlBinary,
                                  MeshFormat::PlyAscii, MeshFormat::PlyBinaryLittleEndian,
                                  MeshFormat::PlyBinaryLittleEndianDouble};
    const auto write_throws = [](const TriangleSoup& soup, MeshFormat format) {
        try {
            (void)meshready::write_mesh_bytes(soup, format);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };

    const double bad_values[] = {std::numeric_limits<double>::quiet_NaN(),
                                 std::numeric_limits<double>::infinity(),
                                 -std::numeric_limits<double>::infinity()};
    for (double bad : bad_values) {
        TriangleSoup soup = make_single_triangle();
        soup.vertices[1].x = bad;
        for (MeshFormat format : formats) {
            EXPECT(write_throws(soup, format));
        }
    }

    // A face with a repeated vertex index is degenerate and must not be
    // written in any format.
    const std::array<int, 3> degenerate_faces[] = {{0, 1, 1}, {0, 0, 0}, {2, 1, 2}};
    for (const std::array<int, 3>& face : degenerate_faces) {
        TriangleSoup soup = make_single_triangle();
        soup.faces[0] = face;
        for (MeshFormat format : formats) {
            EXPECT(write_throws(soup, format));
        }
    }
}

}  // namespace

int main() {
    fs::create_directories(kDir);
    test_round_trips();
    test_stl_corner_duplication();
    test_binary_stl_with_solid_header();
    test_ascii_stl_grammar();
    test_ply_details();
    test_ply_added_face_property();
    test_viewer_demo_marks_new_faces();
    test_errors_and_report();
    test_memory_bytes_match_files();
    test_ply_huge_element_counts_are_rejected();
    test_malformed_binary_stl();
    test_malformed_ply();
    test_double_ply_round_trip();
    test_write_rejects_non_finite_and_degenerate();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
