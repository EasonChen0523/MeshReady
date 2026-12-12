#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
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

inline void write_f64_le(std::ostream& out, double value) {
    unsigned char host[8];
    std::memcpy(host, &value, 8);
    unsigned char bytes[8];
    if (host_little_endian()) {
        std::memcpy(bytes, host, 8);
    } else {
        for (int i = 0; i < 8; ++i) {
            bytes[i] = host[7 - i];
        }
    }
    out.write(reinterpret_cast<const char*>(bytes), 8);
}

inline void check_stream(const std::ostream& out, const std::string& path) {
    if (!out) {
        throw std::runtime_error("failed to write " + path);
    }
}

// Unique temporary path next to `path`, in the same directory, so renaming
// it over `path` stays on one filesystem. The caller writes the temp file,
// flushes and checks the stream, then commits it with commit_temp_file().
// On any failure the destination is left untouched and the temp file is
// removed with remove_temp_file().
inline std::string temp_path_for(const std::string& path) {
    static std::atomic<unsigned long long> counter{0};
    const unsigned long long stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 100; ++attempt) {
        const std::string candidate =
            path + ".tmp-" + std::to_string(stamp + counter.fetch_add(1, std::memory_order_relaxed));
        std::error_code ec;
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    throw std::runtime_error("could not find a free temporary path for " + path);
}

inline void remove_temp_file(const std::string& temp_path) {
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
}

inline void commit_temp_file(const std::string& temp_path, const std::string& path) {
    std::error_code ec;
    std::filesystem::rename(temp_path, path, ec);
    if (ec) {
        remove_temp_file(temp_path);
        throw std::runtime_error("failed to write " + path);
    }
}

}  // namespace byteio
}  // namespace meshready
