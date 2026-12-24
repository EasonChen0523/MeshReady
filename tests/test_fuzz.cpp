// Seeded property tests: random degenerate meshes, extreme and non-finite
// coordinates, truncated and corrupted files. No input may crash, hang, or
// break a property in pipeline_properties.hpp.
//
//   test_fuzz <group> [--seed N] [--cases N] [--out DIR]
//   test_fuzz corpus --out DIR      write the hostile files for the CLI test
//   test_fuzz seeds --out DIR       write a seed corpus for fuzz/repair_fuzzer.cpp
//
// Runs are deterministic for a seed. Each case is saved to
// DIR/<group>_last.{ply,stl} with the matching command line in
// DIR/<group>_last.txt before it runs, so the input survives a crash or a
// timeout. A case that breaks a property is shrunk and saved as
// DIR/<group>_failure.*.
#include "pipeline_properties.hpp"
#include "synthetic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;
using meshready::MeshFormat;
using meshready::TriangleSoup;
using meshready::Vec3;

// Every generated mesh is small, so one case takes milliseconds. This is far
// above that even with sanitizers on a busy machine.
constexpr double kMaxCaseSeconds = 10;

// A real bug tends to break many cases; the first few reproducers are enough.
constexpr int kMaxFailures = 5;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

// std::uniform_*_distribution gives different values in different standard
// libraries; this does not.
class Random {
public:
    explicit Random(std::uint64_t seed) : engine_(seed) {}
    int below(int limit) {
        return static_cast<int>(engine_() % static_cast<std::uint64_t>(limit));
    }
    bool chance(int percent) { return below(100) < percent; }
    double unit() { return static_cast<double>(engine_() >> 11) * 0x1p-53; }
    double symmetric() { return 2 * unit() - 1; }
    template <typename T>
    const T& pick(const std::vector<T>& items) {
        return items[static_cast<std::size_t>(below(static_cast<int>(items.size())))];
    }

private:
    std::mt19937_64 engine_;
};

// --- Files --------------------------------------------------------------

// write_mesh_bytes refuses what these tests need to feed the readers
// (non-finite coordinates, repeated indices), so the files are encoded here.
void put_little_endian(Bytes& out, std::uint64_t bits, int width) {
    for (int index = 0; index < width; ++index) {
        out.push_back(static_cast<unsigned char>((bits >> (8 * index)) & 0xffu));
    }
}

void put_real(Bytes& out, double value, bool wide) {
    if (wide) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        put_little_endian(out, bits, 8);
        return;
    }
    const float narrow = static_cast<float>(value);
    std::uint32_t bits = 0;
    std::memcpy(&bits, &narrow, sizeof(bits));
    put_little_endian(out, bits, 4);
}

void put_text(Bytes& out, const std::string& text) {
    out.insert(out.end(), text.begin(), text.end());
}

std::string number(double value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

std::string point_text(const Vec3& p) {
    return number(p.x) + " " + number(p.y) + " " + number(p.z) + "\n";
}

Bytes encode(const TriangleSoup& soup, MeshFormat format) {
    Bytes out;
    const auto corner = [&soup](const std::array<int, 3>& face, std::size_t index) -> const Vec3& {
        return soup.vertices[static_cast<std::size_t>(face[index])];
    };
    if (format == MeshFormat::StlAscii) {
        put_text(out, "solid fuzz\n");
        for (const std::array<int, 3>& face : soup.faces) {
            put_text(out, "facet normal 0 0 0\nouter loop\n");
            for (std::size_t index = 0; index < 3; ++index) {
                put_text(out, "vertex " + point_text(corner(face, index)));
            }
            put_text(out, "endloop\nendfacet\n");
        }
        put_text(out, "endsolid fuzz\n");
        return out;
    }
    if (format == MeshFormat::StlBinary) {
        out.assign(80, 0);
        put_little_endian(out, soup.faces.size(), 4);
        for (const std::array<int, 3>& face : soup.faces) {
            out.insert(out.end(), 12, 0);
            for (std::size_t index = 0; index < 3; ++index) {
                put_real(out, corner(face, index).x, false);
                put_real(out, corner(face, index).y, false);
                put_real(out, corner(face, index).z, false);
            }
            put_little_endian(out, 0, 2);
        }
        return out;
    }
    const bool ascii = format == MeshFormat::PlyAscii;
    const bool wide = format != MeshFormat::PlyBinaryLittleEndian;
    const std::string type = wide ? "double" : "float";
    put_text(out, std::string("ply\nformat ") + (ascii ? "ascii" : "binary_little_endian") +
                      " 1.0\nelement vertex " + std::to_string(soup.vertices.size()) +
                      "\nproperty " + type + " x\nproperty " + type + " y\nproperty " + type +
                      " z\nelement face " + std::to_string(soup.faces.size()) +
                      "\nproperty list uchar int vertex_indices\nend_header\n");
    for (const Vec3& p : soup.vertices) {
        if (ascii) {
            put_text(out, point_text(p));
        } else {
            put_real(out, p.x, wide);
            put_real(out, p.y, wide);
            put_real(out, p.z, wide);
        }
    }
    for (const std::array<int, 3>& face : soup.faces) {
        if (ascii) {
            put_text(out, "3 " + std::to_string(face[0]) + " " + std::to_string(face[1]) + " " +
                              std::to_string(face[2]) + "\n");
        } else {
            out.push_back(3);
            for (const int index : face) {
                put_little_endian(out, static_cast<std::uint32_t>(index), 4);
            }
        }
    }
    return out;
}

const std::vector<MeshFormat>& all_formats() {
    static const std::vector<MeshFormat> formats = {
        MeshFormat::StlAscii, MeshFormat::StlBinary, MeshFormat::PlyAscii,
        MeshFormat::PlyBinaryLittleEndian, MeshFormat::PlyBinaryLittleEndianDouble};
    return formats;
}

std::string extension(MeshFormat format) { return meshready::is_stl(format) ? ".stl" : ".ply"; }

void save(const std::string& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        std::cerr << "cannot write " << path << "\n";
        std::exit(2);
    }
}

// --- Running and shrinking ------------------------------------------------

// Repeatedly drop chunks of `items` while `fails` stays true, down to single
// items: the minimizing half of delta debugging. Stops after a time limit.
template <typename T>
void shrink(std::vector<T>& items, const std::function<bool(const std::vector<T>&)>& fails) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::size_t chunk = std::max<std::size_t>(1, items.size() / 2);
    for (;;) {
        bool dropped = false;
        for (std::size_t start = 0; start < items.size();) {
            if (std::chrono::steady_clock::now() > deadline) {
                return;
            }
            std::vector<T> fewer(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(start));
            const std::size_t end = std::min(items.size(), start + chunk);
            fewer.insert(fewer.end(), items.begin() + static_cast<std::ptrdiff_t>(end), items.end());
            if (fails(fewer)) {
                items = std::move(fewer);
                dropped = true;
            } else {
                start = end;
            }
        }
        if (chunk > 1) {
            chunk /= 2;
        } else if (!dropped) {
            return;
        }
    }
}

TriangleSoup without_unused_vertices(const TriangleSoup& soup) {
    std::vector<int> remap(soup.vertices.size(), -1);
    TriangleSoup kept;
    for (std::array<int, 3> face : soup.faces) {
        for (int& index : face) {
            int& target = remap[static_cast<std::size_t>(index)];
            if (target < 0) {
                target = static_cast<int>(kept.vertices.size());
                kept.vertices.push_back(soup.vertices[static_cast<std::size_t>(index)]);
            }
            index = target;
        }
        kept.faces.push_back(face);
    }
    return kept;
}

enum class Expect { Anything, Accepted, Rejected };

struct Runner {
    std::string group;
    std::string directory;
    int cases = 0;
    int accepted = 0;
    int failures = 0;

    // The broken property, or an empty string.
    static std::string problem(const Bytes& bytes, const std::string& name,
                               const fuzzing::PipelineOptions& options, Expect expect,
                               bool* loaded = nullptr) {
        const auto start = std::chrono::steady_clock::now();
        try {
            const bool ok = fuzzing::check_file(bytes, name, options);
            if (loaded != nullptr) {
                *loaded = ok;
            }
            if (ok && expect == Expect::Rejected) {
                return "malformed input was accepted";
            }
            if (!ok && expect == Expect::Accepted) {
                return "valid input was rejected";
            }
        } catch (const fuzzing::Violation& violation) {
            return violation.message;
        }
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        return elapsed.count() > kMaxCaseSeconds ? "took too long" : "";
    }

    void write_case(const std::string& kind, const Bytes& bytes, const std::string& suffix,
                    const fuzzing::PipelineOptions& options, const std::string& note) const {
        const std::string stem = directory + "/" + group + "_" + kind;
        save(stem + suffix, bytes);
        const std::string text =
            note + "\nmeshready " + stem + suffix + " -o out.ply" + fuzzing::cli_flags(options) + "\n";
        save(stem + ".txt", Bytes(text.begin(), text.end()));
    }

    void report(const std::string& what, const std::string& message, const Bytes& bytes,
                const std::string& suffix, const fuzzing::PipelineOptions& options) {
        ++failures;
        write_case("failure" + std::to_string(failures), bytes, suffix, options,
                   what + ": " + message);
        std::cerr << group << " " << what << ": " << message << "\n  reproducer: " << directory
                  << "/" << group << "_failure" << failures << suffix << " (" << bytes.size()
                  << " bytes) flags:" << fuzzing::cli_flags(options) << "\n";
        if (failures == kMaxFailures) {
            std::cerr << "stopping after " << failures << " failures\n";
            std::exit(1);
        }
    }

    bool run(const std::string& what, const Bytes& bytes, const std::string& suffix,
             const fuzzing::PipelineOptions& options, Expect expect) {
        ++cases;
        write_case("last", bytes, suffix, options, what);
        bool loaded = false;
        const std::string message = problem(bytes, "case" + suffix, options, expect, &loaded);
        accepted += loaded ? 1 : 0;
        if (message.empty()) {
            return true;
        }
        Bytes small = bytes;
        // Dropping bytes from an input that should be accepted, or rejected,
        // changes what the right answer is, so only shrink broken properties.
        if (expect == Expect::Anything && message != "took too long") {
            shrink<unsigned char>(small, [&](const Bytes& fewer) {
                return problem(fewer, "case" + suffix, options, expect) == message;
            });
        }
        report(what, message, small, suffix, options);
        return false;
    }

    // As above, but shrinks a failing mesh face by face, which gives a far more
    // readable reproducer than dropping bytes.
    void run_mesh(const std::string& what, const TriangleSoup& soup, MeshFormat format,
                  const fuzzing::PipelineOptions& options, Expect expect) {
        ++cases;
        const Bytes bytes = encode(soup, format);
        write_case("last", bytes, extension(format), options, what);
        bool loaded = false;
        const std::string message =
            problem(bytes, "case" + extension(format), options, expect, &loaded);
        accepted += loaded ? 1 : 0;
        if (message.empty()) {
            return;
        }
        TriangleSoup small = soup;
        const auto fails = [&](const TriangleSoup& candidate) {
            return problem(encode(candidate, format), "case" + extension(format), options,
                           expect) == message;
        };
        if (message != "took too long") {
            shrink<std::array<int, 3>>(small.faces, [&](const std::vector<std::array<int, 3>>& faces) {
                return fails(TriangleSoup{small.vertices, faces, {}});
            });
            const TriangleSoup compact = without_unused_vertices(small);
            if (fails(compact)) {
                small = compact;
            }
        }
        report(what, message, encode(small, format), extension(format), options);
    }
};

// --- Generators -----------------------------------------------------------

fuzzing::PipelineOptions random_options(Random& random) {
    fuzzing::PipelineOptions options;
    options.weld = random.chance(50);
    options.epsilon = random.pick<double>({meshready::kDefaultDuplicateEpsilon, 0, 0.01, 0.25, 3});
    options.remove = random.chance(30);
    options.keep_largest = random.chance(50);
    options.min_faces = random.below(6);
    options.fix = random.chance(50);
    options.fill = random.chance(80);
    options.max_boundary_edges = random.pick<int>({0, 3, 8, 128, 512});
    options.fill_all = random.chance(50);
    return options;
}

TriangleSoup make_grid(int side) {
    TriangleSoup soup;
    for (int row = 0; row <= side; ++row) {
        for (int column = 0; column <= side; ++column) {
            soup.vertices.push_back(
                {static_cast<double>(column), static_cast<double>(row), 0});
        }
    }
    for (int row = 0; row < side; ++row) {
        for (int column = 0; column < side; ++column) {
            const int at = row * (side + 1) + column;
            soup.faces.push_back({at, at + 1, at + side + 1});
            soup.faces.push_back({at + 1, at + side + 2, at + side + 1});
        }
    }
    return soup;
}

// A torus grid. An odd twist in the seam makes it non-orientable.
TriangleSoup make_ring(int around, int across, bool twisted) {
    TriangleSoup soup;
    for (int i = 0; i < around; ++i) {
        for (int j = 0; j < across; ++j) {
            const double u = 6.283185307179586 * i / around;
            const double v = 6.283185307179586 * j / across;
            soup.vertices.push_back({(3 + std::cos(v)) * std::cos(u), (3 + std::cos(v)) * std::sin(u),
                                     std::sin(v)});
        }
    }
    const auto at = [&](int i, int j) {
        if (i == around) {
            i = 0;
            j = twisted ? across - j : j;
        }
        return i * across + ((j % across) + across) % across;
    };
    for (int i = 0; i < around; ++i) {
        for (int j = 0; j < across; ++j) {
            soup.faces.push_back({at(i, j), at(i + 1, j), at(i, j + 1)});
            soup.faces.push_back({at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
        }
    }
    return soup;
}

// Faces between random vertices: mostly non-manifold, some repeated, some with
// a repeated vertex.
TriangleSoup make_random_soup(Random& random) {
    TriangleSoup soup;
    const int vertices = 1 + random.below(random.chance(50) ? 6 : 40);
    const int faces = random.below(80);
    for (int index = 0; index < vertices; ++index) {
        soup.vertices.push_back({random.symmetric(), random.symmetric(), random.symmetric()});
    }
    for (int index = 0; index < faces; ++index) {
        soup.faces.push_back(
            {random.below(vertices), random.below(vertices), random.below(vertices)});
    }
    return soup;
}

TriangleSoup make_hub(Random& random) {
    TriangleSoup soup;
    const int count = 3 + random.below(40);
    soup.vertices.push_back({0, 0, 1});
    for (int index = 0; index < count; ++index) {
        const double angle = 6.283185307179586 * index / count;
        soup.vertices.push_back({std::cos(angle), std::sin(angle), 0});
        soup.faces.push_back({0, 1 + index, 1 + (index + 1) % count});
    }
    return soup;
}

TriangleSoup random_mesh(Random& random) {
    TriangleSoup soup;
    switch (random.below(9)) {
    case 0: soup = make_tetrahedron(); break;
    case 1: soup = make_open_cube(); break;
    case 2: soup = make_nonmanifold_fan(); break;
    case 3: soup = make_ring(3 + random.below(6), 3 + random.below(5), random.chance(50)); break;
    case 4: soup = make_hub(random); break;
    case 5: soup = make_vertex_touching_triangles(); break;
    case 6:
    case 7: soup = make_grid(1 + random.below(9)); break;
    default: soup = make_random_soup(random); break;
    }
    // Damage the topology.
    const int damage = random.below(5);
    for (int step = 0; step < damage && !soup.faces.empty(); ++step) {
        const std::size_t face =
            static_cast<std::size_t>(random.below(static_cast<int>(soup.faces.size())));
        const int vertex = random.below(static_cast<int>(soup.vertices.size()));
        std::array<int, 3> copy = soup.faces[face];
        switch (random.below(6)) {
        case 0:  // hole
            soup.faces.erase(soup.faces.begin() + static_cast<std::ptrdiff_t>(face));
            break;
        case 1:  // repeated face
            soup.faces.push_back(copy);
            break;
        case 2:  // flipped face
            std::swap(soup.faces[face][0], soup.faces[face][1]);
            break;
        case 3:  // double-sided face
            std::swap(copy[0], copy[1]);
            soup.faces.push_back(copy);
            break;
        case 4:  // corner moved to an unrelated vertex
            soup.faces[face][static_cast<std::size_t>(random.below(3))] = vertex;
            break;
        default:  // vertex no face uses, on top of another one
            soup.vertices.push_back(soup.vertices[static_cast<std::size_t>(vertex)]);
            break;
        }
    }
    return soup;
}

void flatten_some_faces(TriangleSoup& soup, Random& random) {
    if (soup.vertices.empty()) {
        return;
    }
    const auto any = [&]() -> Vec3& {
        return soup.vertices[static_cast<std::size_t>(
            random.below(static_cast<int>(soup.vertices.size())))];
    };
    switch (random.below(5)) {
    case 0:  // every vertex at one point
        for (Vec3& p : soup.vertices) {
            p = {1, 2, 3};
        }
        break;
    case 1:  // every vertex on one line
        for (Vec3& p : soup.vertices) {
            p = {p.x, p.x, p.x};
        }
        break;
    case 2:  // few distinct positions
        for (Vec3& p : soup.vertices) {
            p = {std::round(p.x), std::round(p.y), std::round(p.z)};
        }
        break;
    case 3:  // some vertices moved onto others
        for (int step = 1 + random.below(6); step > 0; --step) {
            const Vec3 target = any();
            any() = target;
        }
        break;
    default:  // some corners moved onto the opposite edge
        for (int step = 1 + random.below(6); step > 0 && !soup.faces.empty(); --step) {
            const std::array<int, 3> face = random.pick(soup.faces);
            const Vec3 a = soup.vertices[static_cast<std::size_t>(face[0])];
            const Vec3 b = soup.vertices[static_cast<std::size_t>(face[1])];
            const double t = random.unit();
            soup.vertices[static_cast<std::size_t>(face[2])] = {
                a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z)};
        }
        break;
    }
}

double extreme_value(Random& random) {
    const double value = random.pick<double>(
        {0.0, 1e9, 1e15, 0x1p53, 1e19, 1e30, 3.4028234663852886e38, 1e39, 1e154, 1e200,
         std::numeric_limits<double>::max(), 1e-20, 1e-30, 1e-45, 1e-160,
         std::numeric_limits<double>::min(), std::numeric_limits<double>::denorm_min()});
    return random.chance(50) ? -value : value;
}

void stretch(TriangleSoup& soup, Random& random) {
    const auto apply = [&soup](const std::function<double(double)>& map) {
        for (Vec3& p : soup.vertices) {
            p = {map(p.x), map(p.y), map(p.z)};
        }
    };
    const double factor = extreme_value(random);
    const double limit = std::numeric_limits<double>::max();
    switch (random.below(3)) {
    case 0:  // whole mesh huge or tiny
        apply([&](double value) { return std::max(-limit, std::min(limit, value * factor)); });
        break;
    case 1:  // ordinary mesh far from the origin
        apply([&](double value) { return std::max(-limit, std::min(limit, value + factor)); });
        break;
    default:  // a few coordinates out of scale with the rest
        for (int step = 1 + random.below(4); step > 0 && !soup.vertices.empty(); --step) {
            Vec3& p = soup.vertices[static_cast<std::size_t>(
                random.below(static_cast<int>(soup.vertices.size())))];
            (random.chance(50) ? p.x : p.z) = extreme_value(random);
        }
        break;
    }
}

bool encodes_non_finite(const TriangleSoup& soup, MeshFormat format) {
    const bool narrow =
        format == MeshFormat::StlBinary || format == MeshFormat::PlyBinaryLittleEndian;
    const auto bad = [&](const Vec3& p) {
        const auto lost = [&](double value) {
            return !std::isfinite(narrow ? static_cast<double>(static_cast<float>(value)) : value);
        };
        return lost(p.x) || lost(p.y) || lost(p.z);
    };
    if (!meshready::is_stl(format)) {
        return std::any_of(soup.vertices.begin(), soup.vertices.end(), bad);
    }
    // STL has no vertex list, so an unused vertex is not in the file.
    for (const std::array<int, 3>& face : soup.faces) {
        for (const int index : face) {
            if (bad(soup.vertices[static_cast<std::size_t>(index)])) {
                return true;
            }
        }
    }
    return false;
}

// --- Groups -----------------------------------------------------------------

void run_topology(Runner& runner, Random& random, int cases) {
    for (int index = 0; index < cases; ++index) {
        const TriangleSoup soup = random_mesh(random);
        runner.run_mesh("case " + std::to_string(index), soup, random.pick(all_formats()),
                        random_options(random), Expect::Accepted);
    }
}

void run_zero_area(Runner& runner, Random& random, int cases) {
    for (int index = 0; index < cases; ++index) {
        TriangleSoup soup = random_mesh(random);
        flatten_some_faces(soup, random);
        runner.run_mesh("case " + std::to_string(index), soup, random.pick(all_formats()),
                        random_options(random), Expect::Accepted);
    }
}

void run_extreme(Runner& runner, Random& random, int cases) {
    for (int index = 0; index < cases; ++index) {
        TriangleSoup soup = random_mesh(random);
        if (random.chance(30)) {
            flatten_some_faces(soup, random);
        }
        stretch(soup, random);
        const MeshFormat format = random.pick(all_formats());
        Expect expect = encodes_non_finite(soup, format) ? Expect::Rejected : Expect::Accepted;
        if ((format == MeshFormat::StlAscii || format == MeshFormat::PlyAscii) &&
            fuzzing::has_subnormal(soup)) {
            expect = Expect::Anything;  // KNOWN ISSUE subnormal_ascii
        }
        runner.run_mesh("case " + std::to_string(index), soup, format, random_options(random),
                        expect);
    }
}

void run_non_finite(Runner& runner, Random& random, int cases) {
    for (int index = 0; index < cases; ++index) {
        TriangleSoup soup = random_mesh(random);
        for (int step = 1 + random.below(3); step > 0; --step) {
            Vec3& p = soup.vertices[static_cast<std::size_t>(
                random.below(static_cast<int>(soup.vertices.size())))];
            const double value = random.pick<double>({kNan, -kNan, kInf, -kInf});
            const int axis = random.below(3);
            (axis == 0 ? p.x : axis == 1 ? p.y : p.z) = value;
        }
        const MeshFormat format = random.pick(all_formats());
        runner.run_mesh("case " + std::to_string(index), soup, format, random_options(random),
                        encodes_non_finite(soup, format) ? Expect::Rejected : Expect::Accepted);
    }
}

// Every prefix of a valid file. A cut that loses data must be rejected.
void run_truncated(Runner& runner, Random& random, int) {
    fuzzing::PipelineOptions options;
    options.weld = options.fix = options.fill = true;
    options.max_boundary_edges = 128;
    const std::vector<TriangleSoup> meshes = {make_single_triangle(), make_tetrahedron(),
                                              make_open_cube()};
    for (const MeshFormat format : all_formats()) {
        const bool ascii = format == MeshFormat::StlAscii || format == MeshFormat::PlyAscii;
        for (const TriangleSoup& soup : meshes) {
            const Bytes whole = encode(soup, format);
            const std::string name = meshready::to_string(format);
            for (std::size_t length = 0; length < whole.size(); ++length) {
                Expect expect = Expect::Rejected;
                if (format == MeshFormat::StlAscii) {
                    // KNOWN ISSUE truncated_ascii_stl: a cut between facets is
                    // accepted without a warning.
                    expect = Expect::Anything;
                } else if (ascii && length + 1 >= whole.size()) {
                    expect = Expect::Accepted;  // only the last newline is missing
                }
                runner.run(name + " cut to " + std::to_string(length) + " bytes",
                           Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)),
                           extension(format), options, expect);
            }
            if (format != MeshFormat::StlAscii) {
                Bytes longer = whole;
                longer.push_back(static_cast<unsigned char>('0' + random.below(10)));
                runner.run(name + " with a trailing byte", longer, extension(format), options,
                           Expect::Rejected);
            }
        }
    }
}

// Valid files with random damage. Most are rejected; whatever still loads goes
// through the whole pipeline.
void run_corrupt(Runner& runner, Random& random, int cases) {
    const std::vector<std::string> words = {
        "nan", "-inf", "1e999", "1e-999", "-1", "0", "3", "4", "255", "2147483647", "2147483648",
        "4294967295", "99999999999999999999", "0x10", "list", "double", "uchar", "\n", " ",
        "element vertex 1\n", "element extra 5\n", "property int x\n", "end_header\n", "facet",
        "endloop", "endsolid", "vertex", "solid"};
    for (int index = 0; index < cases; ++index) {
        const TriangleSoup soup = random_mesh(random);
        const MeshFormat format = random.pick(all_formats());
        Bytes bytes = encode(soup, format);
        for (int step = random.chance(70) ? 1 : 2 + random.below(3); step > 0 && !bytes.empty();
             --step) {
            const int size = static_cast<int>(bytes.size());
            // The header decides how everything after it is read.
            const int at = random.chance(70) ? random.below(size) : random.below(std::min(size, 260));
            const auto position = bytes.begin() + at;
            const int length = 1 + random.below(std::min(size - at, 40));
            switch (random.below(8)) {
            case 0:
            case 6:
                *position = static_cast<unsigned char>(random.below(256));
                break;
            case 1:
            case 7:
                *position = static_cast<unsigned char>(*position ^ (1 << random.below(8)));
                break;
            case 2:
                bytes.erase(position, position + length);
                break;
            case 3: {
                const Bytes chunk(position, position + length);
                bytes.insert(position, chunk.begin(), chunk.end());
                break;
            }
            case 4: {
                const std::string& word = random.pick(words);
                bytes.insert(position, word.begin(), word.end());
                break;
            }
            default: {  // replace the number at or after this position
                const auto digit = [](unsigned char c) { return c >= '0' && c <= '9'; };
                const auto start = std::find_if(position, bytes.end(), digit);
                const auto end = std::find_if_not(start, bytes.end(), digit);
                const std::string& word = random.pick(words);
                const auto offset = start - bytes.begin();
                bytes.erase(start, end);
                bytes.insert(bytes.begin() + offset, word.begin(), word.end());
                break;
            }
            }
        }
        const std::string suffix = random.chance(3) ? (extension(format) == ".stl" ? ".ply" : ".stl")
                                                    : extension(format);
        runner.run("case " + std::to_string(index), bytes, suffix, random_options(random),
                   Expect::Anything);
    }
}

// Hand-written hostile files. The same files go through the CLI in
// tests/cli_hostile.cmake.
struct HostileFile {
    std::string name;
    Bytes bytes;
    Expect expect;
};

std::vector<HostileFile> hostile_files() {
    std::vector<HostileFile> files;
    const auto add = [&files](const std::string& name, const Bytes& bytes, Expect expect) {
        files.push_back({name, bytes, expect});
    };
    const auto text = [&](const std::string& name, const std::string& content, Expect expect) {
        add(name, Bytes(content.begin(), content.end()), expect);
    };
    for (const std::string suffix : {".stl", ".ply"}) {
        text("empty" + suffix, "", Expect::Rejected);
        text("one_newline" + suffix, "\n", Expect::Rejected);
        add("one_null" + suffix, Bytes(1, 0), Expect::Rejected);
        add("nulls" + suffix, Bytes(200, 0), Expect::Rejected);
        add("ones" + suffix, Bytes(200, 0xff), Expect::Rejected);
    }
    for (const MeshFormat format : all_formats()) {
        const std::string name = meshready::to_string(format);
        const TriangleSoup triangle = make_single_triangle();
        const Bytes whole = encode(triangle, format);
        add("no_faces_" + name + extension(format), encode(TriangleSoup{}, format),
            Expect::Accepted);
        add("half_" + name + extension(format),
            Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(whole.size() / 2)),
            Expect::Rejected);
        add("wrong_extension_" + name + (meshready::is_stl(format) ? ".ply" : ".stl"), whole,
            Expect::Rejected);
        for (const auto& bad : {std::make_pair("nan", kNan), std::make_pair("inf", kInf),
                                std::make_pair("minus_inf", -kInf)}) {
            TriangleSoup broken = triangle;
            broken.vertices[1].y = bad.second;
            add(std::string(bad.first) + "_" + name + extension(format), encode(broken, format),
                Expect::Rejected);
        }
        TriangleSoup point = triangle;
        point.vertices.assign(3, Vec3{1, 1, 1});
        add("point_face_" + name + extension(format), encode(point, format), Expect::Accepted);
        TriangleSoup line = triangle;
        line.vertices[2] = {2, 0, 0};
        add("line_face_" + name + extension(format), encode(line, format), Expect::Accepted);
        TriangleSoup huge = make_open_cube();
        for (Vec3& p : huge.vertices) {
            p = {p.x * 3e38, p.y * 3e38, p.z * 3e38};
        }
        add("huge_" + name + extension(format), encode(huge, format), Expect::Accepted);
    }
    // Counts that the file cannot hold must be refused before allocating.
    Bytes lying(84, 0);
    for (const std::uint32_t count : {1u, 715827882u, 0x7fffffffu, 0xffffffffu}) {
        for (int index = 0; index < 4; ++index) {
            lying[80 + static_cast<std::size_t>(index)] =
                static_cast<unsigned char>((count >> (8 * index)) & 0xffu);
        }
        add("stl_count_" + std::to_string(count) + ".stl", lying, Expect::Rejected);
    }
    for (const std::string encoding : {"ascii", "binary_little_endian"}) {
        for (const std::string count : {"-1", "2147483647", "9223372036854775807", "1e9", "x"}) {
            const std::string xyz = "property float x\nproperty float y\nproperty float z\n";
            const std::string list = "property list uchar int vertex_indices\nend_header\n";
            const std::string head = "ply\nformat " + encoding + " 1.0\nelement vertex ";
            text("ply_vertices_" + count + "_" + encoding + ".ply",
                 head + count + "\n" + xyz + "element face 0\n" + list, Expect::Rejected);
            text("ply_faces_" + count + "_" + encoding + ".ply",
                 head + "0\n" + xyz + "element face " + count + "\n" + list, Expect::Rejected);
        }
    }
    const auto ply = [](const std::string& face) {
        return "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\n"
               "property float z\nelement face 1\nproperty list int int vertex_indices\n"
               "end_header\n0 0 0\n1 0 0\n0 1 0\n" + face + "\n";
    };
    text("index_negative.ply", ply("3 0 1 -1"), Expect::Rejected);
    text("index_past_end.ply", ply("3 0 1 3"), Expect::Rejected);
    text("index_overflow.ply", ply("3 0 1 4294967298"), Expect::Rejected);
    text("polygon_count_negative.ply", ply("-3 0 1 2"), Expect::Rejected);
    text("polygon_count_huge.ply", ply("2147483647 0 1 2"), Expect::Rejected);
    text("index_repeated.ply", ply("3 0 1 1"), Expect::Accepted);
    text("ply_header_only.ply", "ply\nformat ascii 1.0\n", Expect::Rejected);
    text("ply_no_elements.ply", "ply\nformat ascii 1.0\nend_header\n", Expect::Rejected);
    // An element without properties takes no bytes, however many there are.
    text("ply_empty_records.ply",
         "ply\nformat ascii 1.0\nelement pad 2147483647\nelement vertex 0\nproperty float x\n"
         "property float y\nproperty float z\nelement face 0\n"
         "property list uchar int vertex_indices\nend_header\n",
         Expect::Accepted);
    return files;
}

void run_hostile(Runner& runner, Random& random, int) {
    for (const HostileFile& file : hostile_files()) {
        for (int repeat = 0; repeat < 20; ++repeat) {
            if (!runner.run(file.name, file.bytes, file.name.substr(file.name.size() - 4),
                            random_options(random), file.expect)) {
                break;
            }
        }
    }
}

// The shrinker itself must find the one bad face, or it would hand out
// misleading reproducers.
void check_shrinker() {
    std::vector<int> items;
    for (int index = 0; index < 100; ++index) {
        items.push_back(index);
    }
    shrink<int>(items, [](const std::vector<int>& kept) {
        return std::count(kept.begin(), kept.end(), 17) == 1 &&
               std::count(kept.begin(), kept.end(), 83) == 1;
    });
    if (items != std::vector<int>{17, 83}) {
        std::cerr << "the shrinker is broken\n";
        std::exit(1);
    }
}

}  // namespace

int main(int argc, char** argv) {
    struct Group {
        const char* name;
        void (*run)(Runner&, Random&, int);
        int cases;
        int min_accepted_percent;  // so a generator cannot quietly go stale
    };
    const Group groups[] = {
        {"topology", run_topology, 2500, 100}, {"zero_area", run_zero_area, 2500, 100},
        {"extreme", run_extreme, 2500, 50},    {"non_finite", run_non_finite, 1500, 0},
        {"truncated", run_truncated, 0, 0},    {"corrupt", run_corrupt, 5000, 10},
        {"hostile", run_hostile, 0, 10},
    };
    const std::string wanted = argc > 1 ? argv[1] : "";
    std::string directory = ".";
    unsigned long long seed = 1;
    int cases = -1;
    for (int index = 2; index + 1 < argc; index += 2) {
        const std::string flag = argv[index];
        if (flag == "--seed") {
            seed = std::strtoull(argv[index + 1], nullptr, 10);
        } else if (flag == "--cases") {
            cases = std::atoi(argv[index + 1]);
        } else if (flag == "--out") {
            directory = argv[index + 1];
        } else {
            std::cerr << "unknown option " << flag << "\n";
            return 2;
        }
    }
    if (wanted == "corpus") {
        for (const HostileFile& file : hostile_files()) {
            const char* prefix = file.expect == Expect::Accepted ? "accept_" : "reject_";
            save(directory + "/" + prefix + file.name, file.bytes);
        }
        return 0;
    }
    if (wanted == "seeds") {
        // Two option bytes and then the file, as repair_fuzzer.cpp reads them.
        Random random(seed);
        for (int index = 0; index < 200; ++index) {
            const MeshFormat format = random.pick(all_formats());
            Bytes bytes = encode(random_mesh(random), format);
            const int options = 2 * random.below(128) + (meshready::is_stl(format) ? 1 : 0);
            const Bytes head = {static_cast<unsigned char>(options),
                                static_cast<unsigned char>(random.below(256))};
            bytes.insert(bytes.begin(), head.begin(), head.end());
            save(directory + "/seed" + std::to_string(index), bytes);
        }
        return 0;
    }
    check_shrinker();
    for (const Group& group : groups) {
        if (wanted != group.name) {
            continue;
        }
        Runner runner;
        runner.group = wanted;
        runner.directory = directory;
        Random random(seed);
        group.run(runner, random, cases >= 0 ? cases : group.cases);
        std::cout << wanted << ": seed " << seed << ", " << runner.cases << " cases, "
                  << runner.accepted << " accepted, " << runner.failures << " failed\n";
        if (100LL * runner.accepted < 1LL * group.min_accepted_percent * runner.cases) {
            std::cerr << "too few inputs were accepted to test the repair passes\n";
            return 1;
        }
        return runner.failures == 0 ? 0 : 1;
    }
    std::cerr << "usage: test_fuzz <group> [--seed N] [--cases N] [--out DIR]\n";
    return 2;
}
