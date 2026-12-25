#pragma once
#include <memory>
#include <new>
#include <type_traits>

namespace lcpp {
// The plugin checks complete mutable bindings and the actual selected constructor.
template <class T> [[clang::annotate("lcpp.swap")]] inline void swap(T &a, T &b) noexcept {
  static_assert(!std::is_const<T>::value && !std::is_volatile<T>::value && !std::is_array<T>::value &&
                    std::is_nothrow_move_constructible<T>::value &&
                    std::is_nothrow_destructible<T>::value,
                "[LCPP008] swap needs mutable values with nonthrowing move and destruction");
  auto pa = std::addressof(a);
  auto pb = std::addressof(b);
  if (pa == pb)
    return;
  T tmp(static_cast<T &&>(a));
  pa->~T();
  ::new (static_cast<void *>(pa)) T(static_cast<T &&>(b));
  pb->~T();
  ::new (static_cast<void *>(pb)) T(static_cast<T &&>(tmp));
}
} // namespace lcpp
