#pragma once

#include <iostream>
#include <vector>

namespace deskmate::test {

inline int& failures() {
  static int count = 0;
  return count;
}

struct TestCase {
  const char* name;
  void (*run)();
};

inline int run_test_suite(const std::vector<TestCase>& tests,
                          const char* pass_banner) {
  for (const auto& test : tests) {
    const int before = failures();
    test.run();
    std::cout << (failures() == before ? "PASS " : "FAIL ") << test.name
              << '\n';
  }
  if (failures() != 0) {
    std::cerr << failures() << " test assertion(s) failed\n";
    return 1;
  }
  std::cout << pass_banner << '\n';
  return 0;
}

}  // namespace deskmate::test

#define CHECK(condition)                                                                  \
  do {                                                                                    \
    if (!(condition)) {                                                                   \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #condition << '\n'; \
      ++::deskmate::test::failures();                                                     \
      return;                                                                             \
    }                                                                                     \
  } while (false)

#define CHECK_EQ(actual, expected)                                                       \
  do {                                                                                   \
    const auto& actual_value = (actual);                                                 \
    const auto& expected_value = (expected);                                             \
    if (!(actual_value == expected_value)) {                                             \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK_EQ failed: " #actual          \
                << " != " #expected << '\n';                                             \
      ++::deskmate::test::failures();                                                    \
      return;                                                                            \
    }                                                                                    \
  } while (false)
