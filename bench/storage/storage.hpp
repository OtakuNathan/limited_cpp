#pragma once
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

// Experiment only. T must support transparent replacement, genuine nothrow
// movement and nonthrowing destruction. No retained subobject addresses.
namespace experiment {
template <class T> struct storage {
  T value;
  static_assert(std::is_nothrow_move_constructible<T>::value && std::is_nothrow_destructible<T>::value,
                "unsafe reconstruction");
  explicit storage(T v) noexcept : value(std::move(v)) {}
  storage(storage &&) noexcept = default;
  storage(const storage &) = delete;
  storage &operator=(const storage &) = delete;
  storage &operator=(storage &&rhs) noexcept {
    if (this != std::addressof(rhs)) {
      void *p = std::addressof(value);
      value.~T();
      ::new (p) T(std::move(rhs.value));
    }
    return *this;
  }
};
} // namespace experiment
