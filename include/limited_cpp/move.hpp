#pragma once
#include <type_traits>

namespace lcpp {
// The plugin also checks the selected constructor. Traits alone accept copies.
template <class T> [[clang::annotate("lcpp.move")]] inline T move(T &source) noexcept {
  static_assert(!std::is_reference<T>::value && !std::is_const<T>::value && !std::is_volatile<T>::value &&
                    std::is_nothrow_move_constructible<T>::value && std::is_nothrow_destructible<T>::value,
                "[LCPP004] move requires a mutable value with nonthrowing move and destruction");
  return static_cast<T &&>(source);
}
} // namespace lcpp
