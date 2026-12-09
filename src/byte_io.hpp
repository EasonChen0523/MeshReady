#pragma once

#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace meshready {
namespace byteio {

inline bool host_little_endian() {
    const std::uint16_t value = 1;
    unsigned char bytes[2];
    std::memcpy(bytes, &value, sizeof(bytes));
    return bytes[0] == 1;
}

inline std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("failed to open " + path);
    }
    in.seekg(0, std::ios::end);
    const std::streamoff end = in.tellg();
    if (end < 0) {
        throw std::runtime_error("failed to read " + path);
    }
    in.seekg(0, std::ios::beg);
    std::vector<unsigned char> data(static_cast<std::size_t>(end));
    if (!data.empty()) {
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!in) {
            throw std::runtime_error("failed to read " + path);
        }
    }
    return data;
}

inline std::uint16_t read_u16_le(const unsigned char* p) {
    return static_cast<std::uint16_t>(static_cast<unsigned int>(p[0]) |
                                      (static_cast<unsigned int>(p[1]) << 8));
}

inline std::uint32_t read_u32_le(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void write_u16_le(std::ostream& out, std::uint16_t value) {
    const unsigned char bytes[2] = {
        static_cast<unsigned char>(value & 0xffu),
        static_cast<unsigned char>((value >> 8) & 0xffu),
    };
    out.write(reinterpret_cast<const char*>(bytes), 2);
}

inline void write_u32_le(std::ostream& out, std::uint32_t value) {
    const unsigned char bytes[4] = {
        static_cast<unsigned char>(value & 0xffu),
        static_cast<unsigned char>((value >> 8) & 0xffu),
        static_cast<unsigned char>((value >> 16) & 0xffu),
        static_cast<unsigned char>((value >> 24) & 0xffu),
    };
    out.write(reinterpret_cast<const char*>(bytes), 4);
}

inline void write_i32_le(std::ostream& out, int value) {
    write_u32_le(out, static_cast<std::uint32_t>(value));
}

inline float read_f32_le(const unsigned char* p) {
    unsigned char bytes[4];
    if (host_little_endian()) {
        std::memcpy(bytes, p, 4);
    } else {
        bytes[0] = p[3];
        bytes[1] = p[2];
        bytes[2] = p[1];
        bytes[3] = p[0];
    }
    float value = 0.f;
    std::memcpy(&value, bytes, 4);
    return value;
}

inline double read_f64_le(const unsigned char* p) {
    unsigned char bytes[8];
    if (host_little_endian()) {
        std::memcpy(bytes, p, 8);
    } else {
        for (int i = 0; i < 8; ++i) {
            bytes[i] = p[7 - i];
        }
    }
    double value = 0;
    std::memcpy(&value, bytes, 8);
    return value;
}

inline void write_f32_le(std::ostream& out, float value) {
    unsigned char host[4];
    std::memcpy(host, &value, 4);
    unsigned char bytes[4];
    if (host_little_endian()) {
        std::memcpy(bytes, host, 4);
    } else {
        bytes[0] = host[3];
        bytes[1] = host[2];
        bytes[2] = host[1];
        bytes[3] = host[0];
    }
    out.write(reinterpret_cast<const char*>(bytes), 4);
}

inline void check_stream(const std::ostream& out, const std::string& path) {
    if (!out) {
        throw std::runtime_error("failed to write " + path);
    }
}

}  // namespace byteio
}  // namespace meshready
