#pragma once
#include <type_traits>
#include <utility>

namespace lcpp {
template <class F> class defer_guard;
template <class F> defer_guard<F> defer(F callback) noexcept;

template <class F> class defer_guard {
  static_assert(std::is_object<F>::value && std::is_nothrow_move_constructible<F>::value &&
                    std::is_nothrow_destructible<F>::value,
                "[LCPP004] defer needs a value with nonthrowing move and destruction");
  static_assert(noexcept(std::declval<F &>()()),
                "[LCPP007] give the deferred callback a noexcept call operator");

  F callback_;
  bool active_;

  friend defer_guard<F> defer<F>(F) noexcept;
  explicit defer_guard(F &&callback) noexcept : callback_(static_cast<F &&>(callback)), active_(true) {}

public:
  defer_guard(const defer_guard &) = delete;
  defer_guard(const defer_guard &&) = delete;
  defer_guard &operator=(const defer_guard &) = delete;
  defer_guard &operator=(defer_guard &&) = delete;

  defer_guard(defer_guard &&other) noexcept
      : callback_(static_cast<F &&>(other.callback_)), active_(std::exchange(other.active_, false)) {}

  void cancel() noexcept { active_ = false; }

  ~defer_guard() noexcept {
    if (active_)
      callback_();
  }
};

template <class F>
#if __cplusplus >= 201703L
[[nodiscard]]
#elif defined(__clang__) || defined(__GNUC__)
__attribute__((warn_unused_result))
#endif
defer_guard<F> defer(F callback) noexcept {
  return defer_guard<F>(static_cast<F &&>(callback));
}
} // namespace lcpp

#define LCPP_DETAIL_JOIN_IMPL(a, b) a##b
#define LCPP_DETAIL_JOIN(a, b) LCPP_DETAIL_JOIN_IMPL(a, b)
#ifdef __COUNTER__
#define LCPP_DETAIL_DEFER_ID __COUNTER__
#else
#define LCPP_DETAIL_DEFER_ID __LINE__
#endif
#define LCPP_DEFER(...)                                                                                 \
  auto LCPP_DETAIL_JOIN(lcpp_deferred_, LCPP_DETAIL_DEFER_ID) = ::lcpp::defer(__VA_ARGS__)
