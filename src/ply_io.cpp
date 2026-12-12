#include "mesh_io_internal.hpp"

#include "byte_io.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {
namespace {

enum class ScalarKind { Int, Float, Double };

struct Property {
    std::string name;
    bool list = false;
    int count_width = 0;
    bool count_signed = false;
    int value_width = 0;
    ScalarKind value_kind = ScalarKind::Int;
    bool value_signed = true;
};

struct Element {
    std::string name;
    int count = 0;
    std::vector<Property> properties;
};

enum class PlyEncoding { Missing, Ascii, BinaryLittleEndian };

struct Header {
    PlyEncoding encoding = PlyEncoding::Missing;
    std::vector<Element> elements;
    std::size_t data_offset = 0;
};

[[noreturn]] void ply_error(const std::string& message) {
    throw std::runtime_error("PLY: " + message);
}

std::vector<std::string> split_ws(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> tokens;
    std::string word;
    while (in >> word) {
        tokens.push_back(std::move(word));
    }
    return tokens;
}

void set_scalar(Property& property, const std::string& type, bool is_count) {
    int width = 0;
    ScalarKind kind = ScalarKind::Int;
    bool is_signed = true;
    if (type == "char" || type == "int8") {
        width = 1;
    } else if (type == "uchar" || type == "uint8") {
        width = 1;
        is_signed = false;
    } else if (type == "short" || type == "int16") {
        width = 2;
    } else if (type == "ushort" || type == "uint16") {
        width = 2;
        is_signed = false;
    } else if (type == "int" || type == "int32") {
        width = 4;
    } else if (type == "uint" || type == "uint32") {
        width = 4;
        is_signed = false;
    } else if (type == "float" || type == "float32") {
        width = 4;
        kind = ScalarKind::Float;
    } else if (type == "double" || type == "float64") {
        width = 8;
        kind = ScalarKind::Double;
    } else {
        ply_error("unsupported property type '" + type + "'");
    }
    if (is_count) {
        if (kind != ScalarKind::Int) {
            ply_error("list count type must be an integer");
        }
        property.count_width = width;
        property.count_signed = is_signed;
        return;
    }
    property.value_width = width;
    property.value_kind = kind;
    property.value_signed = is_signed;
}

Header parse_header(const std::vector<unsigned char>& data) {
    std::size_t cursor = 0;
    if (data.size() >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
        cursor = 3;
    }
    Header header;
    bool saw_ply = false;
    int current = -1;
    bool done = false;
    while (cursor < data.size()) {
        std::size_t end = cursor;
        while (end < data.size() && data[end] != '\n') {
            ++end;
        }
        std::string line(reinterpret_cast<const char*>(data.data() + cursor), end - cursor);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        cursor = end < data.size() ? end + 1 : end;
        const std::vector<std::string> tokens = split_ws(line);
        if (tokens.empty() || tokens[0] == "comment" || tokens[0] == "obj_info") {
            continue;
        }
        if (!saw_ply) {
            if (tokens[0] != "ply") {
                ply_error("expected 'ply' header");
            }
            saw_ply = true;
            continue;
        }
        if (tokens[0] == "format") {
            if (tokens.size() < 2) {
                ply_error("missing format");
            }
            if (tokens[1] == "ascii") {
                header.encoding = PlyEncoding::Ascii;
            } else if (tokens[1] == "binary_little_endian") {
                header.encoding = PlyEncoding::BinaryLittleEndian;
            } else if (tokens[1] == "binary_big_endian") {
                ply_error("binary_big_endian is not supported");
            } else {
                ply_error("unknown format '" + tokens[1] + "'");
            }
            continue;
        }
        if (tokens[0] == "element") {
            if (tokens.size() != 3) {
                ply_error("malformed element line");
            }
            long long count = 0;
            try {
                std::size_t used = 0;
                count = std::stoll(tokens[2], &used, 10);
                if (used != tokens[2].size()) {
                    throw std::runtime_error("bad");
                }
            } catch (const std::runtime_error&) {
                ply_error("invalid element count '" + tokens[2] + "'");
            } catch (const std::exception&) {
                ply_error("invalid element count '" + tokens[2] + "'");
            }
            if (count < 0 || count > static_cast<long long>(std::numeric_limits<int>::max())) {
                ply_error("element count is out of range");
            }
            Element element;
            element.name = tokens[1];
            element.count = static_cast<int>(count);
            header.elements.push_back(std::move(element));
            current = static_cast<int>(header.elements.size()) - 1;
            continue;
        }
        if (tokens[0] == "property") {
            if (current < 0) {
                ply_error("property line before element");
            }
            Property property;
            if (tokens.size() >= 2 && tokens[1] == "list") {
                if (tokens.size() != 5) {
                    ply_error("malformed list property");
                }
                property.list = true;
                property.name = tokens[4];
                set_scalar(property, tokens[2], true);
                set_scalar(property, tokens[3], false);
            } else {
                if (tokens.size() != 3) {
                    ply_error("malformed property");
                }
                property.name = tokens[2];
                set_scalar(property, tokens[1], false);
            }
            header.elements[static_cast<std::size_t>(current)].properties.push_back(
                std::move(property));
            continue;
        }
        if (tokens[0] == "end_header") {
            header.data_offset = cursor;
            done = true;
            break;
        }
        ply_error("unexpected header line '" + tokens[0] + "'");
    }
    if (!saw_ply || !done) {
        ply_error("missing end_header");
    }
    if (header.encoding == PlyEncoding::Missing) {
        ply_error("missing format");
    }
    return header;
}

// Validated view of a header: the vertex and face elements (in whichever
// order the file declares them), the face list that holds the indices, the
// optional `added` flag property, and whether x/y/z are all double. Any
// other element is skippable only if all its properties are fixed-size
// scalars; validate_header() rejects one with a list property by name.
struct PlyLayout {
    const Element* vertex = nullptr;
    const Element* face = nullptr;
    int index_property = -1;
    int added_property = -1;
    bool double_precision_input = false;
};

PlyLayout validate_header(const Header& header);

int vertex_index_property(const Element& face) {
    int named = -1;
    int lists = 0;
    int only_list = -1;
    for (int index = 0; index < static_cast<int>(face.properties.size()); ++index) {
        const Property& property = face.properties[static_cast<std::size_t>(index)];
        if (!property.list) {
            continue;
        }
        ++lists;
        only_list = index;
        if (property.name == "vertex_indices" || property.name == "vertex_index") {
            named = index;
        }
    }
    if (named >= 0) {
        return named;
    }
    if (lists == 1) {
        return only_list;
    }
    ply_error("face element has no vertex index list");
}

// First integer scalar named "added", or -1. A float or a list with that name
// is not the flag; those properties are skipped like any other extra field.
int face_added_property_index(const Element& face) {
    for (int index = 0; index < static_cast<int>(face.properties.size()); ++index) {
        const Property& property = face.properties[static_cast<std::size_t>(index)];
        if (!property.list && property.name == "added" && property.value_kind == ScalarKind::Int) {
            return index;
        }
    }
    return -1;
}

PlyLayout validate_header(const Header& header) {
    PlyLayout layout;
    for (const Element& element : header.elements) {
        if (element.name == "vertex") {
            if (layout.vertex != nullptr) {
                ply_error("duplicate vertex element");
            }
            layout.vertex = &element;
        } else if (element.name == "face") {
            if (layout.face != nullptr) {
                ply_error("duplicate face element");
            }
            layout.face = &element;
        } else {
            for (const Property& property : element.properties) {
                if (property.list) {
                    ply_error("unsupported element '" + element.name + "' with list property '" +
                              property.name + "' cannot be skipped");
                }
            }
        }
    }
    if (layout.vertex == nullptr || layout.face == nullptr) {
        ply_error("file must contain vertex and face elements");
    }
    for (const Property& property : layout.vertex->properties) {
        if (property.list) {
            ply_error("list properties on vertices are not supported");
        }
    }
    const char* const axes[3] = {"x", "y", "z"};
    bool all_double = true;
    for (const char* axis : axes) {
        int seen = 0;
        for (const Property& property : layout.vertex->properties) {
            if (property.name == axis) {
                ++seen;
                if (property.value_kind != ScalarKind::Double) {
                    all_double = false;
                }
            }
        }
        if (seen == 0) {
            ply_error("vertex element must have x, y, and z properties");
        }
        if (seen > 1) {
            ply_error(std::string("duplicate vertex property '") + axis + "'");
        }
    }
    layout.double_precision_input = all_double;
    layout.index_property = vertex_index_property(*layout.face);
    layout.added_property = face_added_property_index(*layout.face);
    return layout;
}

void store_added_flag(std::vector<unsigned char>& flags, std::int64_t value, int face_index) {
    if (value < 0 || value > 255) {
        ply_error("face " + std::to_string(face_index) + " added property is out of range");
    }
    flags.push_back(static_cast<unsigned char>(value));
}

void attach_added_flags(TriangleSoup& soup, int added_property, std::vector<unsigned char>& flags) {
    if (added_property < 0) {
        return;
    }
    if (flags.size() != soup.faces.size()) {
        ply_error("added property does not cover every face");
    }
    soup.face_added = std::move(flags);
}

// Minimum bytes one record of an element can occupy in the file body: one
// byte per ASCII token, or the summed property widths for binary. A header
// that claims more records than the remaining bytes could possibly hold is
// rejected here, before any reserve(), so a few-kilobyte file cannot make
// the reader try to allocate gigabytes.
std::size_t min_record_bytes(const Element& element, int index_property, bool ascii) {
    std::size_t bytes = 0;
    for (int index = 0; index < static_cast<int>(element.properties.size()); ++index) {
        const Property& property = element.properties[static_cast<std::size_t>(index)];
        if (ascii) {
            bytes += 1;  // one token, for a scalar or a list count
            if (property.list && index == index_property) {
                bytes += 3;  // three index tokens of a triangle face
            }
        } else if (property.list) {
            bytes += static_cast<std::size_t>(property.count_width);
            if (index == index_property) {
                bytes += 3 * static_cast<std::size_t>(property.value_width);
            }
        } else {
            bytes += static_cast<std::size_t>(property.value_width);
        }
    }
    return bytes;
}

void check_counts_fit(const Header& header, const PlyLayout& layout, std::size_t remaining,
                      bool ascii) {
    for (const Element& element : header.elements) {
        const int index_property = &element == layout.face ? layout.index_property : -1;
        const std::size_t record_min = min_record_bytes(element, index_property, ascii);
        if (record_min == 0 || element.count == 0) {
            continue;
        }
        if (static_cast<unsigned long long>(element.count) > remaining / record_min) {
            if (&element == layout.vertex) {
                ply_error("vertex count is too large for the file size");
            }
            if (&element == layout.face) {
                ply_error("face count is too large for the file size");
            }
            ply_error("element '" + element.name + "' count is too large for the file size");
        }
    }
}

std::string read_token(std::istream& in, const std::string& what) {
    std::string token;
    in >> token;
    if (!in) {
        ply_error("ASCII file ended while reading " + what);
    }
    return token;
}

double read_ascii_double(std::istream& in, const std::string& what) {
    const std::string token = read_token(in, what);
    try {
        std::size_t used = 0;
        const double value = std::stod(token, &used);
        if (used != token.size() || !std::isfinite(value)) {
            ply_error("invalid number '" + token + "' for " + what);
        }
        return value;
    } catch (const std::runtime_error&) {
        throw;
    } catch (const std::exception&) {
        ply_error("invalid number '" + token + "' for " + what);
    }
}

long long read_ascii_int(std::istream& in, const std::string& what) {
    const std::string token = read_token(in, what);
    try {
        std::size_t used = 0;
        const long long value = std::stoll(token, &used, 10);
        if (used != token.size()) {
            ply_error("invalid integer '" + token + "' for " + what);
        }
        return value;
    } catch (const std::runtime_error&) {
        throw;
    } catch (const std::exception&) {
        ply_error("invalid integer '" + token + "' for " + what);
    }
}

void check_face_index(long long index, int vertex_count, int face_index) {
    if (index < 0 || index >= static_cast<long long>(vertex_count)) {
        ply_error("face " + std::to_string(face_index) + " references out-of-range vertex " +
                  std::to_string(index));
    }
}

void read_ascii_vertices(std::istream& in, const Element& vertex, ImportedSoup& imported) {
    imported.soup.vertices.reserve(static_cast<std::size_t>(vertex.count));
    for (int index = 0; index < vertex.count; ++index) {
        Vec3 position;
        bool got_x = false;
        bool got_y = false;
        bool got_z = false;
        for (const Property& property : vertex.properties) {
            const std::string what = "vertex " + std::to_string(index);
            if (property.name == "x") {
                position.x = read_ascii_double(in, what);
                got_x = true;
            } else if (property.name == "y") {
                position.y = read_ascii_double(in, what);
                got_y = true;
            } else if (property.name == "z") {
                position.z = read_ascii_double(in, what);
                got_z = true;
            } else {
                (void)read_token(in, what);
            }
        }
        if (!got_x || !got_y || !got_z) {
            ply_error("vertex is missing x, y, or z");
        }
        imported.soup.vertices.push_back(position);
    }
}

void read_ascii_faces(std::istream& in, const PlyLayout& layout, ImportedSoup& imported,
                      std::vector<unsigned char>& added_flags) {
    const Element& face = *layout.face;
    imported.soup.faces.reserve(static_cast<std::size_t>(face.count));
    for (int face_index = 0; face_index < face.count; ++face_index) {
        std::array<int, 3> triangle{{0, 0, 0}};
        for (int property_index = 0; property_index < static_cast<int>(face.properties.size());
             ++property_index) {
            const Property& property = face.properties[static_cast<std::size_t>(property_index)];
            const std::string what = "face " + std::to_string(face_index);
            if (!property.list) {
                if (property_index == layout.added_property) {
                    const long long value = read_ascii_int(in, what + " added");
                    store_added_flag(added_flags, value, face_index);
                } else {
                    (void)read_token(in, what);
                }
                continue;
            }
            const long long count = read_ascii_int(in, what + " list count");
            if (count < 0 || count > 1000000) {
                ply_error("face vertex list is too long");
            }
            if (property_index == layout.index_property) {
                if (count != 3) {
                    ply_error("only triangle faces are supported (face " +
                              std::to_string(face_index) + " has " + std::to_string(count) +
                              " vertices)");
                }
                for (int corner = 0; corner < 3; ++corner) {
                    const long long index = read_ascii_int(in, what);
                    check_face_index(index, layout.vertex->count, face_index);
                    triangle[static_cast<std::size_t>(corner)] = static_cast<int>(index);
                }
            } else {
                for (long long skip = 0; skip < count; ++skip) {
                    (void)read_token(in, what);
                }
            }
        }
        imported.soup.faces.push_back(triangle);
    }
}

// Skip an unknown element whose properties are all fixed-size scalars
// (validate_header rejected any with a list property): one token per
// property per record.
void skip_ascii_element(std::istream& in, const Element& element) {
    if (element.properties.empty()) {
        return;  // records occupy no tokens
    }
    for (int index = 0; index < element.count; ++index) {
        for (std::size_t property = 0; property < element.properties.size(); ++property) {
            (void)read_token(in, "element '" + element.name + "'");
        }
    }
}

ImportedSoup read_ascii_body(const Header& header, const std::vector<unsigned char>& data) {
    const PlyLayout layout = validate_header(header);
    check_counts_fit(header, layout, data.size() - header.data_offset, true);
    std::vector<unsigned char> added_flags;
    if (layout.added_property >= 0) {
        added_flags.reserve(static_cast<std::size_t>(layout.face->count));
    }
    std::string body(reinterpret_cast<const char*>(data.data() + header.data_offset),
                     data.size() - header.data_offset);
    std::istringstream in(body);

    ImportedSoup imported;
    imported.format = MeshFormat::PlyAscii;
    imported.double_precision_input = layout.double_precision_input;
    // Elements are read in header order, so face may precede vertex; face
    // indices are checked against the declared vertex count.
    for (const Element& element : header.elements) {
        if (&element == layout.vertex) {
            read_ascii_vertices(in, element, imported);
        } else if (&element == layout.face) {
            read_ascii_faces(in, layout, imported, added_flags);
        } else {
            skip_ascii_element(in, element);
        }
    }
    std::string extra;
    if (in >> extra) {
        ply_error("trailing extra tokens after ASCII PLY body");
    }
    attach_added_flags(imported.soup, layout.added_property, added_flags);
    return imported;
}

class Cursor {
public:
    Cursor(const std::vector<unsigned char>& data, std::size_t position)
        : data_(data), position_(position) {}

    const unsigned char* take(std::size_t count) {
        if (position_ > data_.size() || count > data_.size() - position_) {
            ply_error("binary file is truncated");
        }
        const unsigned char* pointer = data_.data() + position_;
        position_ += count;
        return pointer;
    }

    void skip(std::uint64_t count) {
        if (position_ > data_.size() || count > data_.size() - position_) {
            ply_error("binary file is truncated");
        }
        position_ += static_cast<std::size_t>(count);
    }

    bool at_end() const { return position_ == data_.size(); }

private:
    const std::vector<unsigned char>& data_;
    std::size_t position_;
};

std::int64_t read_le_int(const unsigned char* bytes, int width, bool is_signed) {
    if (width <= 0 || width > 8) {
        ply_error("invalid integer width " + std::to_string(width));
    }
    std::uint64_t bits = 0;
    for (int index = 0; index < width; ++index) {
        bits |= static_cast<std::uint64_t>(bytes[index]) << (8 * index);
    }
    if (width == 8) {
        // No sign extension needed; reinterpret the bits. An unsigned value
        // above INT64_MAX wraps negative, which callers reject as a negative
        // count/index/flag.
        std::int64_t value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
    if (!is_signed) {
        return static_cast<std::int64_t>(bits);
    }
    const int bit_count = width * 8;  // < 64 here, so the shifts are safe
    const std::uint64_t sign = 1ULL << (bit_count - 1);
    if ((bits & sign) != 0) {
        bits |= ~((1ULL << bit_count) - 1ULL);
    }
    return static_cast<std::int64_t>(bits);
}

double read_binary_scalar(Cursor& cursor, const Property& property) {
    const unsigned char* bytes = cursor.take(static_cast<std::size_t>(property.value_width));
    if (property.value_kind == ScalarKind::Float) {
        return static_cast<double>(byteio::read_f32_le(bytes));
    }
    if (property.value_kind == ScalarKind::Double) {
        return byteio::read_f64_le(bytes);
    }
    return static_cast<double>(read_le_int(bytes, property.value_width, property.value_signed));
}

void read_binary_vertices(Cursor& cursor, const Element& vertex, ImportedSoup& imported) {
    imported.soup.vertices.reserve(static_cast<std::size_t>(vertex.count));
    for (int index = 0; index < vertex.count; ++index) {
        Vec3 position;
        bool got_x = false;
        bool got_y = false;
        bool got_z = false;
        for (const Property& property : vertex.properties) {
            const double value = read_binary_scalar(cursor, property);
            if (property.name == "x") {
                position.x = value;
                got_x = true;
            } else if (property.name == "y") {
                position.y = value;
                got_y = true;
            } else if (property.name == "z") {
                position.z = value;
                got_z = true;
            }
        }
        if (!got_x || !got_y || !got_z) {
            ply_error("vertex is missing x, y, or z");
        }
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            ply_error("non-finite vertex coordinate");
        }
        imported.soup.vertices.push_back(position);
    }
}

void read_binary_faces(Cursor& cursor, const PlyLayout& layout, ImportedSoup& imported,
                       std::vector<unsigned char>& added_flags) {
    const Element& face = *layout.face;
    const Property& index_list = face.properties[static_cast<std::size_t>(layout.index_property)];
    if (index_list.value_kind != ScalarKind::Int) {
        ply_error("face vertex indices must be an integer type");
    }
    imported.soup.faces.reserve(static_cast<std::size_t>(face.count));
    for (int face_index = 0; face_index < face.count; ++face_index) {
        std::array<int, 3> triangle{{0, 0, 0}};
        for (int property_index = 0; property_index < static_cast<int>(face.properties.size());
             ++property_index) {
            const Property& property = face.properties[static_cast<std::size_t>(property_index)];
            if (!property.list) {
                if (property_index == layout.added_property) {
                    const unsigned char* bytes =
                        cursor.take(static_cast<std::size_t>(property.value_width));
                    const std::int64_t value =
                        read_le_int(bytes, property.value_width, property.value_signed);
                    store_added_flag(added_flags, value, face_index);
                } else {
                    (void)cursor.take(static_cast<std::size_t>(property.value_width));
                }
                continue;
            }
            const unsigned char* count_bytes =
                cursor.take(static_cast<std::size_t>(property.count_width));
            const std::int64_t count =
                read_le_int(count_bytes, property.count_width, property.count_signed);
            if (count < 0 || count > 1000000) {
                ply_error("face vertex list is too long");
            }
            if (property_index == layout.index_property) {
                if (count != 3) {
                    ply_error("only triangle faces are supported (face " +
                              std::to_string(face_index) + " has " + std::to_string(count) +
                              " vertices)");
                }
                for (int corner = 0; corner < 3; ++corner) {
                    const unsigned char* bytes =
                        cursor.take(static_cast<std::size_t>(property.value_width));
                    const std::int64_t index =
                        read_le_int(bytes, property.value_width, property.value_signed);
                    check_face_index(index, layout.vertex->count, face_index);
                    triangle[static_cast<std::size_t>(corner)] = static_cast<int>(index);
                }
            } else {
                cursor.skip(static_cast<std::uint64_t>(count) *
                            static_cast<std::uint64_t>(property.value_width));
            }
        }
        imported.soup.faces.push_back(triangle);
    }
}

// Skip an unknown element whose properties are all fixed-size scalars
// (validate_header rejected any with a list property).
void skip_binary_element(Cursor& cursor, const Element& element) {
    std::uint64_t record_bytes = 0;
    for (const Property& property : element.properties) {
        record_bytes += static_cast<std::uint64_t>(property.value_width);
    }
    cursor.skip(record_bytes * static_cast<std::uint64_t>(element.count));
}

ImportedSoup read_binary_body(const Header& header, const std::vector<unsigned char>& data) {
    const PlyLayout layout = validate_header(header);
    check_counts_fit(header, layout, data.size() - header.data_offset, false);
    std::vector<unsigned char> added_flags;
    if (layout.added_property >= 0) {
        added_flags.reserve(static_cast<std::size_t>(layout.face->count));
    }
    Cursor cursor(data, header.data_offset);

    ImportedSoup imported;
    imported.double_precision_input = layout.double_precision_input;
    imported.format = layout.double_precision_input
                          ? MeshFormat::PlyBinaryLittleEndianDouble
                          : MeshFormat::PlyBinaryLittleEndian;
    // Elements are read in header order, so face may precede vertex; face
    // indices are checked against the declared vertex count.
    for (const Element& element : header.elements) {
        if (&element == layout.vertex) {
            read_binary_vertices(cursor, element, imported);
        } else if (&element == layout.face) {
            read_binary_faces(cursor, layout, imported, added_flags);
        } else {
            skip_binary_element(cursor, element);
        }
    }
    if (!cursor.at_end()) {
        ply_error("trailing extra bytes after binary PLY body");
    }
    attach_added_flags(imported.soup, layout.added_property, added_flags);
    return imported;
}

}  // namespace

ImportedSoup read_ply_bytes(const std::vector<unsigned char>& data, const std::string& path) {
    if (data.empty()) {
        throw std::runtime_error("PLY: file is empty: " + path);
    }
    const Header header = parse_header(data);
    if (header.encoding == PlyEncoding::Ascii) {
        return read_ascii_body(header, data);
    }
    return read_binary_body(header, data);
}

namespace {

void check_ply_soup(const TriangleSoup& soup) {
    validate_soup(soup);
    if (!soup.face_added.empty() && soup.face_added.size() != soup.faces.size()) {
        throw std::runtime_error("PLY: face added flags do not match the face count");
    }
}

void write_binary_faces(std::ostream& out, const TriangleSoup& soup, bool mark_added);

// Writes without validating; callers validate once via check_ply_soup().
void write_ply_stream_unchecked(std::ostream& out, const TriangleSoup& soup, bool ascii,
                                bool double_precision) {
    // Empty face_added means "omit the property", which keeps the default PLY
    // bytes the same. A non-empty vector is the per-face uchar flag.
    const bool mark_added = !soup.face_added.empty();
    out << "ply\n";
    out << "format " << (ascii ? "ascii 1.0" : "binary_little_endian 1.0") << "\n";
    out << "comment written by MeshReady\n";
    if (mark_added) {
        out << "comment face property added is 1 for faces appended by repair\n";
    }
    out << "element vertex " << soup.vertices.size() << "\n";
    if (ascii || double_precision) {
        out << "property double x\n";
        out << "property double y\n";
        out << "property double z\n";
    } else {
        out << "property float x\n";
        out << "property float y\n";
        out << "property float z\n";
    }
    out << "element face " << soup.faces.size() << "\n";
    out << "property list uchar int vertex_indices\n";
    if (mark_added) {
        out << "property uchar added\n";
    }
    out << "end_header\n";
    if (ascii) {
        out << std::setprecision(std::numeric_limits<double>::max_digits10);
        for (const Vec3& vertex : soup.vertices) {
            out << vertex.x << ' ' << vertex.y << ' ' << vertex.z << '\n';
        }
        for (std::size_t face_index = 0; face_index < soup.faces.size(); ++face_index) {
            const std::array<int, 3>& face = soup.faces[face_index];
            out << "3 " << face[0] << ' ' << face[1] << ' ' << face[2];
            if (mark_added) {
                out << ' ' << static_cast<unsigned int>(soup.face_added[face_index]);
            }
            out << '\n';
        }
    } else if (double_precision) {
        for (const Vec3& vertex : soup.vertices) {
            byteio::write_f64_le(out, vertex.x);
            byteio::write_f64_le(out, vertex.y);
            byteio::write_f64_le(out, vertex.z);
        }
        write_binary_faces(out, soup, mark_added);
    } else {
        for (const Vec3& vertex : soup.vertices) {
            byteio::write_f32_le(out, static_cast<float>(vertex.x));
            byteio::write_f32_le(out, static_cast<float>(vertex.y));
            byteio::write_f32_le(out, static_cast<float>(vertex.z));
        }
        write_binary_faces(out, soup, mark_added);
    }
}

void write_binary_faces(std::ostream& out, const TriangleSoup& soup, bool mark_added) {
    for (std::size_t face_index = 0; face_index < soup.faces.size(); ++face_index) {
        const std::array<int, 3>& face = soup.faces[face_index];
        const unsigned char count = 3;
        out.write(reinterpret_cast<const char*>(&count), 1);
        byteio::write_i32_le(out, face[0]);
        byteio::write_i32_le(out, face[1]);
        byteio::write_i32_le(out, face[2]);
        if (mark_added) {
            const unsigned char flag = soup.face_added[face_index];
            out.write(reinterpret_cast<const char*>(&flag), 1);
        }
    }
}

}  // namespace

void write_ply_stream(std::ostream& out, const TriangleSoup& soup, bool ascii,
                      bool double_precision) {
    if (ascii && double_precision) {
        throw std::runtime_error("--double is only supported for binary PLY output");
    }
    check_ply_soup(soup);
    write_ply_stream_unchecked(out, soup, ascii, double_precision);
}

void write_ply_file(const std::string& path, const TriangleSoup& soup, bool ascii,
                    bool double_precision) {
    if (ascii && double_precision) {
        throw std::runtime_error("--double is only supported for binary PLY output");
    }
    // Reject a bad mesh before creating the file.
    check_ply_soup(soup);
    // Write to a temp file in the same directory and rename it over the
    // destination, so a failure mid-write leaves the old file untouched
    // instead of a truncated one.
    const std::string temp = byteio::temp_path_for(path);
    try {
        std::ofstream out(temp, std::ios::binary);
        if (!out) {
            throw std::runtime_error("failed to open " + path + " for writing");
        }
        write_ply_stream_unchecked(out, soup, ascii, double_precision);  // validated above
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
