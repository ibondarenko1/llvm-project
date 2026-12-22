// RUN: rm -rf %t && mkdir %t
// RUN: split-file %s %t
// RUN: clang-tidy -config-file=%t/config -fix %t/filter.cpp \
// RUN:   -line-filter='[{"name":"filter.cpp","lines":[[2,3]]}]' -- -std=c++17
// RUN: FileCheck %s --check-prefix=FILTER < %t/filter.cpp
// RUN: clang-tidy -config-file=%t/config -fix %t/late.cpp %t/main.hpp %t/module.cpp -- -std=c++20 -I%t
// RUN: FileCheck %s --check-prefix=LATE < %t/late.cpp
// RUN: FileCheck %s --check-prefix=HEADER < %t/main.hpp
// RUN: FileCheck %s --check-prefix=MODULE < %t/module.cpp
// RUN: clang-tidy -config-file=%t/config -fix %t/old.cpp -- -std=c++14
// RUN: FileCheck %s --check-prefix=OLD < %t/old.cpp

// FILTER: #include <array>
// FILTER-NOT: #include <array>
// FILTER: int f() { int a[1] = {}; return a[0]; }
// FILTER-NEXT: int g() { ::std::array<int, 1> b = {}; return b[0]; }
// FILTER-NEXT: int h() { ::std::array<int, 1> c = {}; return c[0]; }
// LATE-NOT: #include
// LATE: int late() { int a[1] = {}; return a[0]; }
// LATE-NEXT: #include <array>
// HEADER-NOT: #include
// HEADER: inline int read() { int a[1] = {}; return a[0]; }
// MODULE-NOT: #include
// MODULE: export module test;
// MODULE-NEXT: export int read() { int a[1] = {}; return a[0]; }
// OLD-NOT: #include
// OLD: int read() { int a[1] = {}; return a[0]; }

//--- config
Checks: '-*,modernize-avoid-c-arrays'
CheckOptions:
  modernize-avoid-c-arrays.FixLocalArrays: true

//--- filter.cpp
int f() { int a[1] = {}; return a[0]; }
int g() { int b[1] = {}; return b[0]; }
int h() { int c[1] = {}; return c[0]; }

//--- late.cpp
int late() { int a[1] = {}; return a[0]; }
#include <array>

//--- array

//--- main.hpp
inline int read() { int a[1] = {}; return a[0]; }

//--- module.cpp
export module test;
export int read() { int a[1] = {}; return a[0]; }

//--- old.cpp
int read() { int a[1] = {}; return a[0]; }
