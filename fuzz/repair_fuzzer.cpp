// libFuzzer target for the whole tool: load, diagnose, repair, write, reload.
//
// The first two input bytes choose the format family and the repair options;
// the rest is the file contents. Breaking a property from
// tests/pipeline_properties.hpp aborts, so libFuzzer saves the input.
//
// Build and run instructions are in fuzz/README.md.
#include "../tests/pipeline_properties.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2) {
        return 0;
    }
    const double epsilons[4] = {meshready::kDefaultDuplicateEpsilon, 0, 0.01, 1};
    const int limits[4] = {512, 128, 8, 3};
    fuzzing::PipelineOptions options;
    options.weld = (data[0] & 2) != 0;
    options.remove = (data[0] & 4) != 0;
    options.keep_largest = (data[0] & 8) != 0;
    options.fix = (data[0] & 16) != 0;
    options.fill = (data[0] & 32) != 0;
    options.fill_all = (data[0] & 64) != 0;
    options.epsilon = epsilons[data[1] & 3];
    options.max_boundary_edges = limits[(data[1] >> 2) & 3];
    options.min_faces = data[1] >> 4;
    const char* name = (data[0] & 1) == 0 ? "fuzz.ply" : "fuzz.stl";
    try {
        fuzzing::check_file(std::vector<unsigned char>(data + 2, data + size), name, options);
    } catch (const fuzzing::Violation& violation) {
        std::fprintf(stderr, "property violated: %s\nflags:%s\n", violation.message.c_str(),
                     fuzzing::cli_flags(options).c_str());
        std::abort();
    }
    return 0;
}
