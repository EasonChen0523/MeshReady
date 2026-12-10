#pragma once

#include <iostream>

inline int g_failures = 0;

template <typename T, typename U>
void expect_eq(const T& got, const U& expected, const char* expr, const char* file, int line) {
    if (!(got == expected)) {
        std::cerr << file << ":" << line << " failed: " << expr << " (" << got << " vs " << expected
                  << ")\n";
        ++g_failures;
    }
}

#define EXPECT(cond)                                                                          \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::cerr << __FILE__ << ":" << __LINE__ << " failed: " << #cond << "\n";       \
            ++g_failures;                                                                     \
        }                                                                                     \
    } while (0)

#define EXPECT_EQ(a, b) ::expect_eq((a), (b), #a " == " #b, __FILE__, __LINE__)
