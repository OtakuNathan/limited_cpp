#pragma once
#include <cstddef>
#include <cstdint>
#include <type_traits>
#ifndef NDEBUG
#include <cstdio>
#include <cstdlib>
#endif

namespace lcpp {
#ifndef NDEBUG
namespace detail {
// There is no alignment requirement to check for void, an incomplete pointee,
// or an integer destination. Do not dereference the input to infer one.
template <class T, class = void> struct target_alignment {
  static constexpr std::size_t value = 0;
};
template <class T> struct target_alignment<T *, decltype(void(alignof(T)))> {
  static constexpr std::size_t value = std::is_object<T>::value ? alignof(T) : 0;
};
template <class T> inline std::uintptr_t address_bits(T *p) noexcept {
  return reinterpret_cast<std::uintptr_t>(p);
}
template <class T> inline std::uintptr_t address_bits(T address) noexcept {
  return static_cast<std::uintptr_t>(address);
}
} // namespace detail
#endif

// Compiler-provided default arguments capture the caller, including in C++14.
template <class To, class From>
[[clang::annotate("lcpp.unsafe_reinterpret")]] inline To
#ifdef NDEBUG
unsafe_reinterpret_cast(From value) noexcept {
#else
unsafe_reinterpret_cast(From value, const char *file = __builtin_FILE(), unsigned line = __builtin_LINE(),
                        const char *function = __builtin_FUNCTION()) noexcept {
#endif
  static_assert(!std::is_reference<To>::value && !std::is_reference<From>::value &&
                    (std::is_pointer<From>::value || std::is_pointer<To>::value) &&
                    (std::is_pointer<From>::value || std::is_integral<From>::value) &&
                    (std::is_pointer<To>::value || std::is_integral<To>::value),
                "[LCPP017] use a pointer or an integer address, never a reference");
#ifndef NDEBUG
  constexpr auto alignment = detail::target_alignment<To>::value;
  const auto bits = detail::address_bits(value);
  const bool invalid = bits % (alignment ? alignment : 1) != 0;
  std::fprintf(stderr, "[LCPP-REINTERPRET] %s:%u %s | %s | address=0x%jx align=%zu %s\n", file, line,
               function, __PRETTY_FUNCTION__, static_cast<std::uintmax_t>(bits), alignment,
               invalid     ? "MISALIGNED"
               : alignment ? "aligned"
                           : "unchecked");
  if (invalid)
    std::abort();
#endif
  return reinterpret_cast<To>(value);
}
} // namespace lcpp
