#include <limited_cpp/defer.hpp>
#include <limited_cpp/move.hpp>
#include <limited_cpp/swap.hpp>
#include <memory>

void on_return(int *p) {
  LCPP_DEFER([p]() noexcept { *p = *p * 10 + 1; });
  LCPP_DEFER([p, digit = 2]() noexcept { *p = *p * 10 + digit; });
  return;
}

int main() {
  int n = 0;
  on_return(&n);
  if (n != 21)
    return 1;

  auto increment = [p = &n]() noexcept { ++*p; };
  {
    auto a = lcpp::defer(increment);
    auto b = lcpp::defer(increment);
    a.cancel();
    a.cancel();
    lcpp::swap(a, b);
    b.cancel();
    auto c = lcpp::move(a);
    lcpp::swap(c, c);
  }
  if (n != 22)
    return 2;

  {
    auto guard =
        lcpp::defer([p = &n, owned = std::make_unique<int>(7)]() noexcept { *p += *owned; });
    auto next = lcpp::move(guard);
  }
  return n != 29;
}
