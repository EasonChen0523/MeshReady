#include "check.hpp"
#include "synthetic.hpp"

#include "meshready/halfedge_mesh.hpp"
#include "meshready/io.hpp"
#include "meshready/report.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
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
    EXPECT(doubles.format == MeshFormat::PlyBinaryLittleEndian);
    EXPECT_EQ(doubles.soup.vertices.size(), std::size_t{3});
    EXPECT_EQ(doubles.soup.vertices[1].x, 1.0);
    EXPECT_EQ(doubles.soup.vertices[2].y, 1.0);
    EXPECT((doubles.soup.faces[0] == std::array<int, 3>{0, 1, 2}));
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
    EXPECT(text.find("\"fill_small_holes\": \"stub\"") != std::string::npos);
    EXPECT(text.find("\"remove_small_components\": \"stub\"") != std::string::npos);
    EXPECT(text.find("\"fix_non_manifold\": \"stub\"") != std::string::npos);
}

}  // namespace

int main() {
    fs::create_directories(kDir);
    test_round_trips();
    test_stl_corner_duplication();
    test_binary_stl_with_solid_header();
    test_ply_details();
    test_errors_and_report();
    if (g_failures != 0) {
        std::cerr << g_failures << " assertion(s) failed\n";
        return 1;
    }
    return 0;
}
