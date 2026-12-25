#pragma once
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace lcpp {
// Probe the same const call made below, including any copy into the member's
// by-value parameter. The result describes query availability, not compatibility.
template <class Dst, class Src, class = void> struct can_query_compatibility : std::false_type {};

template <class Dst, class Src>
struct can_query_compatibility<
    Dst, Src,
    std::enable_if_t<std::is_same<decltype(std::declval<const Dst &>().can_deallocate_from(
                                      std::declval<const Src &>())),
                                  bool>::value>>
    : std::integral_constant<bool, noexcept(std::declval<const Dst &>().can_deallocate_from(
                                       std::declval<const Src &>()))> {};

namespace detail {
// Tag dispatch keeps the invalid member expression out of the diagnostic path in C++14.
template <class Dst, class Src>
constexpr bool query_domain(const Dst &dst, const Src &src, std::true_type) noexcept {
  return dst.can_deallocate_from(src);
}

template <class Dst, class Src>
constexpr bool query_domain(const Dst &, const Src &, std::false_type) noexcept {
  static_assert(can_query_compatibility<Dst, Src>::value,
                "[LCPP018] provide bool can_deallocate_from(Source) const noexcept on the "
                "destination allocator or retain the original allocator");
  return false; // Unreachable: a missing contract is a compile-time error.
}
} // namespace detail

template <class Dst, class Src> constexpr bool can_deallocate_from(Dst dst, Src src) noexcept {
  return detail::query_domain(dst, src, can_query_compatibility<Dst, Src>{});
}

// Counts are in allocator elements. Keep the original base and count.
template <class A>
inline auto allocate(A *allocator, std::size_t count) -> decltype(allocator->allocate(count)) {
  return allocator->allocate(count);
}

// Precondition: no live objects remain. Never inspect the payload or run cleanup.
template <class A, class T> inline void deallocate(A *allocator, T *base, std::size_t count) noexcept {
  allocator->deallocate(base, count);
}

template <class T, class... Args>
inline T *construct_at(T *slot,
                       Args... args) noexcept(std::is_nothrow_constructible<T, Args &&...>::value) {
  return ::new (static_cast<void *>(slot)) T(static_cast<Args &&>(args)...);
}

template <class T> inline void destroy_at(T *object) noexcept {
  static_assert(std::is_nothrow_destructible<T>::value, "[LCPP007] destruction must be nonthrowing");
  object->~T();
}
} // namespace lcpp
