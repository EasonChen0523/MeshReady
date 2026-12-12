// libFuzzer target for the STL/PLY parsers.
//
// The first input byte picks the format family (even = .ply, odd = .stl);
// the rest is handed to load_mesh_bytes() as the file contents. Any
// std::exception is an expected rejection of malformed input, not a bug:
// crashes, sanitizer reports, and hangs are what this target hunts for.
//
// Build and run instructions are in fuzz/README.md.
#include "meshready/io.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 1) {
        return 0;
    }
    const char* name = (data[0] % 2 == 0) ? "fuzz.ply" : "fuzz.stl";
    const std::vector<unsigned char> bytes(data + 1, data + size);
    try {
        (void)meshready::load_mesh_bytes(bytes, name);
    } catch (const std::exception&) {
        // Malformed input is rejected with an exception by design.
    }
    return 0;
}
