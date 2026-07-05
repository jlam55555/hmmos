#pragma once

#include <bit>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace util {

// tag types
struct LambdaRef {};
template <auto F>
  requires std::is_member_function_pointer_v<decltype(F)>
struct MemberFcn {};

/// Like std::function but no heap allocation. This is the size of two
/// pointers, and can contain:
///
/// 1. A raw function pointer
/// 2. A lambda with up to one pointer-size (4 bytes) of captured
///    storage.
///    2a. By extension, an object and its member function
/// 3. A reference to a lambda taking an arbitrary amount of storage,
///    provided that the lambda outlives any invocations of this
///    function.
///
/// If you need behavior like std::function, wrap the state in an
/// object and manage the lifetime of the object yourself.
///
/// TODO: add better compile-time verification that the input function
///       is compatible with the SmallFunction type
/// TODO: allow input functions that take fewer arguments that
///       SmallFunction type
template <typename> class SmallFunction;
template <typename R, typename... Args> class SmallFunction<R(Args...)> {
public:
  constexpr SmallFunction() = default;
  constexpr SmallFunction(const SmallFunction &) = default;
  constexpr SmallFunction(SmallFunction &&) = default;
  constexpr SmallFunction &operator=(const SmallFunction &) = default;
  constexpr SmallFunction &operator=(SmallFunction &&) = default;

  /// ctor taking a lambda (with storage <= sizeof(uintptr)) or a fcn
  /// ptr
  template <typename F>
  SmallFunction(F &&func)
      // don't steal from non-templated ctor. and don't require()
      // sizeof so that we still hit the static_assert below on bad
      // sizes
    requires(!std::same_as<SmallFunction, std::remove_cvref_t<F>>)
  {
    using _F = std::decay_t<F>;
    static_assert(sizeof(std::decay_t<_F>) <= sizeof(uintptr_t),
                  "util::SmallFunction() only supports objects with less "
                  "than sizeof(uintptr_t) of storage");
    _F target = std::forward<F>(func);
    __builtin_memcpy(&data, &target, sizeof(_F));
    invoke = +[](uintptr_t _func, Args... args) -> R {
      char buf[sizeof(_F)];
      __builtin_memcpy(buf, &_func, sizeof(_F));
      return std::bit_cast<_F>(buf)(std::forward<Args>(args)...);
    };
  }

  /// ctor taking a an object and its member function
  template <typename T, auto F>
  SmallFunction(T &obj, MemberFcn<F>)
      : SmallFunction{[&obj](Args... args) {
          return (obj.*F)(std::forward<Args>(args)...);
        }} {}

  /// ctor taking a lambda (with any amount of storage), provided the
  /// lambda outlives any invocations of this object. I.e., taking a
  /// lambda by reference.
  ///
  /// @note Since the lambda must outlive all calls to the SmallFunction,
  ///       this doesn't accept a rvalue reference
  template <typename F> SmallFunction(F &func, LambdaRef) {
    data = std::bit_cast<uintptr_t>(&func);
    invoke = +[](uintptr_t _func, Args... args) -> R {
      return (*std::bit_cast<const F *>(_func))(std::forward<Args>(args)...);
    };
  }

  constexpr R operator()(Args... args) const {
    return invoke(data, std::forward<Args>(args)...);
  }

private:
  R (*invoke)(uintptr_t, Args...) = nullptr;
  uintptr_t data = 0;
};

} // namespace util
