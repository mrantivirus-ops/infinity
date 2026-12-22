// Minimal unit-test framework for the INFINITY compiler (Design §12 test
// strategy). Self-registering tests, no external dependencies, no exception
// use: failed checks are counted and reported to stderr.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

namespace inf_test {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}
inline int& failures() { static int f = 0; return f; }
inline long& checks() { static long c = 0; return c; }

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline int runAll() {
    for (const TestCase& t : registry()) {
        std::printf("[run] %s\n", t.name);
        t.fn();
    }
    std::printf("%ld checks, %d failures, %zu tests\n", checks(), failures(),
                registry().size());
    return failures() == 0 ? 0 : 1;
}

}  // namespace inf_test

#define INF_TEST(name)                                                        \
    static void inf_test_fn_##name();                                          \
    static inf_test::Registrar inf_test_reg_##name(#name, &inf_test_fn_##name); \
    static void inf_test_fn_##name()

#define INF_CHECK(cond)                                                        \
    do {                                                                       \
        ++inf_test::checks();                                                  \
        if (!(cond)) {                                                          \
            ++inf_test::failures();                                            \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #cond, __FILE__, \
                          __LINE__);                                            \
        }                                                                       \
    } while (0)

#define INF_CHECK_EQ(a, b)                                                     \
    do {                                                                       \
        ++inf_test::checks();                                                  \
        if (!((a) == (b))) {                                                   \
            ++inf_test::failures();                                            \
            std::fprintf(stderr, "CHECK_EQ failed: %s == %s (%s:%d)\n", #a, #b,\
                          __FILE__, __LINE__);                                 \
        }                                                                       \
    } while (0)

#define INF_CHECK_MSG(cond, msg)                                               \
    do {                                                                       \
        ++inf_test::checks();                                                  \
        if (!(cond)) {                                                          \
            ++inf_test::failures();                                            \
            std::fprintf(stderr, "CHECK failed: %s: %s (%s:%d)\n", #cond, msg, \
                          __FILE__, __LINE__);                                 \
        }                                                                       \
    } while (0)
