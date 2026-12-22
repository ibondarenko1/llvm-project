// RUN: %check_clang_tidy -std=c++17 %s modernize-avoid-c-arrays %t -- \
// RUN:   -config='{CheckOptions: { modernize-avoid-c-arrays.FixLocalArrays: true }}'

// CHECK-FIXES: #include <array>
// CHECK-FIXES-NOT: #include <array>
// CHECK-FIXES: void consume(const int *);
void consume(const int *);

int suppressed() {
  // NOLINTNEXTLINE(modernize-avoid-c-arrays)
  int suppressed[1] = {};
  // CHECK-FIXES: int suppressed[1] = {};
  return suppressed[0];
}

int indexed() {
  int values[3] = {1, 2, 3};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: ::std::array<int, 3> values = {1, 2, 3};
  return values[1];
}

void pointer() {
  int values[2] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int values[2] = {};
  consume(values);
}

int multiple() {
  int a[1] = {}, count = 1;
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int a[1] = {}, count = 1;
  return a[0] + count;
}

int reversed() {
  int a[3] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int a[3] = {};
  return 1[a];
}

int parenthesized() {
  int partial[4]{1, 2};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: ::std::array<int, 4> partial{1, 2};
  (partial)[2] = 3;
  return partial[2];
}

void unused() {
  int idle[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int idle[1] = {};
}

void mixed() {
  int mixedUses[2] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int mixedUses[2] = {};
  mixedUses[0] = 3;
  consume(mixedUses);
}

int nestedBraces() {
  int nested[2] = {{1}, {2}};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES{LITERAL}: int nested[2] = {{1}, {2}};
  return nested[1];
}

int independentUses() {
  int first[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: ::std::array<int, 1> first = {};
  int escapes[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int escapes[1] = {};
  int last[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: ::std::array<int, 1> last = {};
  consume(escapes);
  return first[0] + escapes[0] + last[0];
}

int incompleteTraversal() {
  int beforeLambda[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int beforeLambda[1] = {};
  int another[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int another[1] = {};
  int n = beforeLambda[0] + another[0];
  return [n] { return n; }();
}

int followingFunction() {
  int a[1] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: ::std::array<int, 1> a = {};
  return a[0];
}

int distance() {
  int values[3] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int values[3] = {};
  return &(values[3]) - &values[0];
}

#define array hidden
int shadowed() {
  int data[2] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int data[2] = {};
  return data[0];
}
#undef array

int useMacro() {
  int items[2] = {};
  // CHECK-MESSAGES: :[[@LINE-1]]:3: warning: do not declare C-style arrays
  // CHECK-FIXES: int items[2] = {};
#define FIRST [0]
  return items FIRST;
#undef FIRST
}
