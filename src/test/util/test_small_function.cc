#include "../nonstd/leak_checker.h"
#include "../test.h"
#include "util/small_function.h"

namespace {

void super_simple_void_fcn() {}
int super_simple_const_fcn() { return 42; }
long simple_fcn(int a, double b, char c) { return a + b + c; }
const auto simple_lambda = [](int b) { return b + 1; };

struct A {
  static int super_simple_static_member_fcn(int a, int b) { return a * b; }
  int mem_fcn(int foo) const { return foo + 2; }
};

} // namespace

TEST_CLASS_WITH_FIXTURE(util, SmallFunction, basic, LeakChecker) {
  // should do nothing
  SmallFunction<void()> empty;
  SmallFunction<void()>{super_simple_void_fcn}();

  TEST_ASSERT(SmallFunction<int()>{super_simple_const_fcn}() ==
              super_simple_const_fcn());

  TEST_ASSERT(SmallFunction<long(int, double, char)>{simple_fcn}(5, 6., 'c') ==
              simple_fcn(5, 6., 'c'));

  TEST_ASSERT(SmallFunction<int(int, int)>{A::super_simple_static_member_fcn}(
                  -2, 4) == A::super_simple_static_member_fcn(-2, 4));

  A obj;
  TEST_ASSERT(SmallFunction<int(int)>{obj, MemberFcn<&A::mem_fcn>{}}(-2) ==
              obj.mem_fcn(-2));

  TEST_ASSERT(SmallFunction<int(int)>{simple_lambda}(5) == simple_lambda(5));

  const int a = 1;
  const int b = 2;
  const auto large_lambda = [a, b](int c) { return a + b + c; };
  // fails to compile: 8 > 4
  // SmallFunction<int(int)> f5 = large_lambda;
  TEST_ASSERT(SmallFunction<int(int)>{large_lambda, LambdaRef{}}(123) ==
              large_lambda(123));
}

TEST_CLASS_WITH_FIXTURE(util, SmallFunction, lambda_lifetime, LeakChecker) {
  // Captured lambda should exceed lambda's scope (for non-LambdaRef)
  SmallFunction<int()> func;
  int expected_val;
  {
    const auto lambda = [] { return 12345; };
    expected_val = lambda();
    func = lambda;
  }
  TEST_ASSERT(func() == expected_val);

  // Lambda can capture by reference. SmallFunction capture should do
  // the same.
  int affected_by_side_effects = 0;
  SmallFunction<void()> func_with_side_effects = [&affected_by_side_effects] {
    ++affected_by_side_effects;
  };
  func_with_side_effects();
  func_with_side_effects();
  func_with_side_effects();
  TEST_ASSERT(affected_by_side_effects == 3);
}

TEST_CLASS_WITH_FIXTURE(util, SmallFunction, compatible_signature,
                        LeakChecker) {
  // SmallFunction can accept a function that takes different
  // arguments, as long as the arguments of the template type are
  // implicitly convertible to the implementation argument types. The
  // actual call has to match the template type.
  SmallFunction<long(long, long, long)> f1 =
      [](double d, int i, char c) -> long { return d + i + c; };
  TEST_ASSERT(f1(1, 2, 3) == 6);

  // NB: SmallFunction requires that the implementation function has
  // the same number of arguments as the template type.
  // SmallFunction<int(int)> f2 = [] { return 42; }; // fails!

  // TODO: could do a more intensive check about perfect forwarding
  // here
}
