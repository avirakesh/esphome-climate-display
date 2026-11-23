// Shared scaffolding for the host test suites: the failure counter, the
// CHECK macro and the suite summary line. The suites stay plain mains on
// purpose (no framework): each compiles and runs with one clang++ line
// (AGENTS.md, "Development workflow").

#pragma once

#include <cstdio>

namespace ecdtest {

inline int &failures() {
  static int count = 0;
  return count;
}

/// Print the suite's result line and return the process exit status.
inline int suite_result(const char *suite) {
  if (failures() == 0) {
    std::printf("all %s tests passed\n", suite);
    return 0;
  }
  std::printf("%s: %d failure(s)\n", suite, failures());
  return 1;
}

}  // namespace ecdtest

#define CHECK(cond)                                                                        \
  do {                                                                                     \
    if (!(cond)) {                                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                          \
      ::ecdtest::failures()++;                                                             \
    }                                                                                      \
  } while (false)
