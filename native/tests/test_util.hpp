#pragma once
// Minimal dependency-free test harness.
#include <cstdio>
#include <cstdlib>
#include <string>

namespace ebtest {
inline int& failures() {
    static int n = 0;
    return n;
}
inline int& checks() {
    static int n = 0;
    return n;
}
}  // namespace ebtest

#define EB_CHECK(cond)                                                                       \
    do {                                                                                     \
        ++ebtest::checks();                                                                  \
        if (!(cond)) {                                                                       \
            ++ebtest::failures();                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
        }                                                                                    \
    } while (0)

#define EB_CHECK_EQ(a, b)                                                                    \
    do {                                                                                     \
        ++ebtest::checks();                                                                  \
        const auto va_ = (a);                                                                \
        const auto vb_ = (b);                                                                \
        if (!(va_ == vb_)) {                                                                 \
            ++ebtest::failures();                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);      \
        }                                                                                    \
    } while (0)

#define EB_TEST_MAIN_END()                                                                   \
    std::printf("%d checks, %d failures\n", ebtest::checks(), ebtest::failures());           \
    return ebtest::failures() == 0 ? 0 : 1
