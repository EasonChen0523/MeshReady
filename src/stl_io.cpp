#include "mesh_io_internal.hpp"

#include "byte_io.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {
namespace {

bool iequal(const std::string& text, const char* literal) {
    const std::size_t length = std::strlen(literal);
    if (text.size() != length) {
        return false;
    }
    for (std::size_t index = 0; index < length; ++index) {
        const unsigned char left = static_cast<unsigned char>(text[index]);
        const unsigned char right = static_cast<unsigned char>(literal[index]);
        if (std::tolower(left) != std::tolower(right)) {
            return false;
        }
    }
    return true;
}

std::size_t skip_bom(const std::vector<unsigned char>& data) {
    if (data.size() >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
        return 3;
    }
    return 0;
}

bool starts_with_solid(const std::vector<unsigned char>& data) {
    std::size_t index = skip_bom(data);
    while (index < data.size() && std::isspace(data[index]) != 0) {
        ++index;
    }
    const char solid[] = "solid";
    if (data.size() < index + 5) {
        return false;
    }
    for (int character = 0; character < 5; ++character) {
        const unsigned char value = data[index + static_cast<std::size_t>(character)];
        if (std::tolower(value) != static_cast<unsigned char>(solid[character])) {
            return false;
        }
    }
    if (index + 5 < data.size() && std::isalnum(data[index + 5]) != 0) {
        return false;
    }
    return true;
}

bool contains_null(const std::vector<unsigned char>& data) {
    return std::find(data.begin(), data.end(), static_cast<unsigned char>(0)) != data.end();
}

bool binary_size_matches(const std::vector<unsigned char>& data) {
    if (data.size() < 84) {
        return false;
    }
    const std::uint32_t count = byteio::read_u32_le(data.data() + 80);
    const std::uint64_t bytes = 84ull + static_cast<std::uint64_t>(count) * 50ull;
    return bytes == data.size();
}

bool stl_is_ascii(const std::vector<unsigned char>& data) {
    // An exact binary size match wins over any text heuristic: a binary STL
    // header may start with "solid" and contain the word "facet", and it is
    // still binary. Only when the size does not match do we try ASCII.
    if (binary_size_matches(data)) {
        return false;
    }
    return starts_with_solid(data) && !contains_null(data);
}

double parse_double(const std::string& token, const std::string& context) {
    try {
        std::size_t used = 0;
        const double value = std::stod(token, &used);
        if (used != token.size()) {
            throw std::runtime_error("STL ASCII: invalid number '" + token + "' " + context);
        }
        return value;
    } catch (const std::runtime_error&) {
        throw;
    } catch (const std::exception&) {
        throw std::runtime_error("STL ASCII: invalid number '" + token + "' " + context);
    }
}

// One whitespace-separated token and the 1-based line it starts on. The
// line is needed because a solid's name is the rest of its "solid" or
// "endsolid" line, and may be several words.
struct Token {
    std::string text;
    std::size_t line = 0;
};

std::vector<Token> tokenize(const std::vector<unsigned char>& data) {
    std::vector<Token> tokens;
    std::string current;
    std::size_t line = 1;
    std::size_t current_line = 1;
    auto flush = [&]() {
        if (!current.empty()) {
            tokens.push_back(Token{std::move(current), current_line});
            current.clear();
        }
    };
    for (std::size_t index = skip_bom(data); index < data.size(); ++index) {
        if (std::isspace(data[index]) != 0) {
            flush();
            if (data[index] == '\n') {
                ++line;
            }
        } else {
            if (current.empty()) {
                current_line = line;
            }
            current.push_back(static_cast<char>(data[index]));
        }
    }
    flush();
    return tokens;
}

const std::string& require_token(const std::vector<Token>& tokens, std::size_t index,
                                  int facet) {
    if (index >= tokens.size()) {
        throw std::runtime_error("STL ASCII: unexpected end of file in facet " +
                                 std::to_string(facet));
    }
    return tokens[index].text;
}

// Skip a "solid" or "endsolid" keyword at tokens[index] and the name after
// it: the rest of that line, stopping early at `stop` (or, after "solid",
// also at "endsolid") so a file written on a single line still parses.
std::size_t skip_name(const std::vector<Token>& tokens, std::size_t index, const char* stop,
                      bool stop_at_endsolid) {
    const std::size_t line = tokens[index].line;
    ++index;
    while (index < tokens.size() && tokens[index].line == line &&
           !iequal(tokens[index].text, stop) &&
           !(stop_at_endsolid && iequal(tokens[index].text, "endsolid"))) {
        ++index;
    }
    return index;
}

// Grammar: one or more "solid <name>" ... "endsolid <name>" blocks, each
// holding zero or more facets. Names run to the end of their line (or to
// the next keyword, for a file written on one line). Every
// solid's facets are read (a file with several solids used to stop at the
// first endsolid and silently drop the rest), and any other token is an
// error (a text file that merely starts with "solid" used to load as an
// empty mesh). A missing endsolid at the very end of the file is tolerated.
ImportedSoup read_stl_ascii(const std::vector<unsigned char>& data) {
    const std::vector<Token> tokens = tokenize(data);
    ImportedSoup imported;
    imported.format = MeshFormat::StlAscii;
    int facet = 0;
    // stl_is_ascii() already checked that the file starts with "solid".
    std::size_t index = tokens.empty() ? 0 : skip_name(tokens, 0, "facet", true);
    bool in_solid = true;
    while (index < tokens.size()) {
        const Token& token = tokens[index];
        if (!in_solid) {
            if (!iequal(token.text, "solid")) {
                throw std::runtime_error("STL ASCII: expected 'solid' after 'endsolid', found '" +
                                         token.text + "' on line " +
                                         std::to_string(token.line));
            }
            index = skip_name(tokens, index, "facet", true);
            in_solid = true;
            continue;
        }
        if (iequal(token.text, "endsolid")) {
            index = skip_name(tokens, index, "solid", false);
            in_solid = false;
            continue;
        }
        if (!iequal(token.text, "facet")) {
            throw std::runtime_error("STL ASCII: expected 'facet' or 'endsolid', found '" +
                                     token.text + "' on line " + std::to_string(token.line));
        }
        ++index;
        if (index < tokens.size() && iequal(tokens[index].text, "normal")) {
            ++index;
            for (int component = 0; component < 3; ++component) {
                parse_double(require_token(tokens, index, facet),
                             "in facet " + std::to_string(facet));
                ++index;
            }
        }
        if (!iequal(require_token(tokens, index, facet), "outer") ||
            !iequal(require_token(tokens, index + 1, facet), "loop")) {
            throw std::runtime_error("STL ASCII: expected 'outer loop' in facet " +
                                     std::to_string(facet));
        }
        index += 2;
        Vec3 corners[3];
        for (int corner = 0; corner < 3; ++corner) {
            if (!iequal(require_token(tokens, index, facet), "vertex")) {
                throw std::runtime_error("STL ASCII: expected 'vertex' in facet " +
                                         std::to_string(facet));
            }
            ++index;
            const std::string context = "in facet " + std::to_string(facet);
            corners[corner].x = parse_double(require_token(tokens, index, facet), context);
            ++index;
            corners[corner].y = parse_double(require_token(tokens, index, facet), context);
            ++index;
            corners[corner].z = parse_double(require_token(tokens, index, facet), context);
            ++index;
        }
        if (!iequal(require_token(tokens, index, facet), "endloop") ||
            !iequal(require_token(tokens, index + 1, facet), "endfacet")) {
            throw std::runtime_error("STL ASCII: expected 'endloop endfacet' in facet " +
                                     std::to_string(facet));
        }
        index += 2;
        if (imported.soup.vertices.size() >
            static_cast<std::size_t>(std::numeric_limits<int>::max() - 3)) {
            throw std::runtime_error("STL ASCII: mesh is too large");
        }
        const int base = static_cast<int>(imported.soup.vertices.size());
        imported.soup.vertices.push_back(corners[0]);
        imported.soup.vertices.push_back(corners[1]);
        imported.soup.vertices.push_back(corners[2]);
        imported.soup.faces.push_back({base, base + 1, base + 2});
        ++facet;
    }
    return imported;
}

ImportedSoup read_stl_binary(const std::vector<unsigned char>& data, const std::string& path) {
    if (data.size() < 84) {
        throw std::runtime_error("STL binary: truncated header in " + path);
    }
    const std::uint32_t count = byteio::read_u32_le(data.data() + 80);
    if (count > static_cast<std::uint32_t>(std::numeric_limits<int>::max() / 3)) {
        throw std::runtime_error("STL binary: triangle count is too large in " + path);
    }
    const std::uint64_t need = 84ull + static_cast<std::uint64_t>(count) * 50ull;
    if (static_cast<std::uint64_t>(data.size()) < need) {
        throw std::runtime_error("STL binary: triangle count exceeds file size in " + path);
    }
    if (static_cast<std::uint64_t>(data.size()) > need) {
        throw std::runtime_error("STL binary: trailing extra bytes after triangle data in " +
                                 path);
    }

    ImportedSoup imported;
    imported.format = MeshFormat::StlBinary;
    imported.soup.vertices.reserve(static_cast<std::size_t>(count) * 3);
    imported.soup.faces.reserve(count);
    std::size_t offset = 84;
    for (std::uint32_t triangle = 0; triangle < count; ++triangle) {
        offset += 12;  // normal, ignored
        Vec3 corners[3];
        for (int corner = 0; corner < 3; ++corner) {
            corners[corner].x = byteio::read_f32_le(data.data() + offset);
            offset += 4;
            corners[corner].y = byteio::read_f32_le(data.data() + offset);
            offset += 4;
            corners[corner].z = byteio::read_f32_le(data.data() + offset);
            offset += 4;
        }
        offset += 2;  // attribute byte count
        const int base = static_cast<int>(imported.soup.vertices.size());
        imported.soup.vertices.push_back(corners[0]);
        imported.soup.vertices.push_back(corners[1]);
        imported.soup.vertices.push_back(corners[2]);
        imported.soup.faces.push_back({base, base + 1, base + 2});
    }
    return imported;
}

}  // namespace

ImportedSoup read_stl_bytes(const std::vector<unsigned char>& data, const std::string& path) {
    if (data.empty()) {
        throw std::runtime_error("STL: file is empty: " + path);
    }
    if (stl_is_ascii(data)) {
        return read_stl_ascii(data);
    }
    return read_stl_binary(data, path);
}

namespace {

void check_stl_soup(const TriangleSoup& soup) {
    validate_soup(soup);
    if (soup.faces.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        throw std::runtime_error("STL: triangle count does not fit in a binary STL");
    }
}

// Writes without validating; callers validate once via check_stl_soup().
void write_stl_stream_unchecked(std::ostream& out, const TriangleSoup& soup, bool ascii) {
    if (ascii) {
        out << std::setprecision(std::numeric_limits<double>::max_digits10);
        out << "solid meshready\n";
        for (const std::array<int, 3>& face : soup.faces) {
            out << "  facet normal 0 0 0\n";
            out << "    outer loop\n";
            for (int corner = 0; corner < 3; ++corner) {
                const Vec3& vertex = soup.vertices[static_cast<std::size_t>(
                    face[static_cast<std::size_t>(corner)])];
                out << "      vertex " << vertex.x << ' ' << vertex.y << ' ' << vertex.z << '\n';
            }
            out << "    endloop\n";
            out << "  endfacet\n";
        }
        out << "endsolid meshready\n";
    } else {
        std::string header(80, '\0');
        const char label[] = "MeshReady binary STL";
        std::memcpy(header.data(), label, sizeof(label));
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        byteio::write_u32_le(out, static_cast<std::uint32_t>(soup.faces.size()));
        for (const std::array<int, 3>& face : soup.faces) {
            byteio::write_f32_le(out, 0.f);
            byteio::write_f32_le(out, 0.f);
            byteio::write_f32_le(out, 0.f);
            for (int corner = 0; corner < 3; ++corner) {
                const Vec3& vertex = soup.vertices[static_cast<std::size_t>(
                    face[static_cast<std::size_t>(corner)])];
                byteio::write_f32_le(out, static_cast<float>(vertex.x));
                byteio::write_f32_le(out, static_cast<float>(vertex.y));
                byteio::write_f32_le(out, static_cast<float>(vertex.z));
            }
            byteio::write_u16_le(out, 0);
        }
    }
}

}  // namespace

void write_stl_stream(std::ostream& out, const TriangleSoup& soup, bool ascii) {
    check_stl_soup(soup);
    write_stl_stream_unchecked(out, soup, ascii);
}

void write_stl_file(const std::string& path, const TriangleSoup& soup, bool ascii) {
    // Reject a bad mesh before creating the file.
    check_stl_soup(soup);
    // Write to a temp file in the same directory and rename it over the
    // destination, so a failure mid-write leaves the old file untouched
    // instead of a truncated one.
    const std::string temp = byteio::temp_path_for(path);
    try {
        std::ofstream out(temp, std::ios::binary);
        if (!out) {
            throw std::runtime_error("failed to open " + path + " for writing");
        }
        write_stl_stream_unchecked(out, soup, ascii);  // already validated above
        out.flush();
        byteio::check_stream(out, path);
        out.close();
        byteio::check_stream(out, path);
    } catch (...) {
        byteio::remove_temp_file(temp);
        throw;
    }
    byteio::commit_temp_file(temp, path);
}

}  // namespace meshready
