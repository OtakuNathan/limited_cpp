#include <lease.hpp>
#include <limited_cpp/swap.hpp>
#include <memory>
#include <vector>

struct Resource {
  std::unique_ptr<int> data;
  explicit Resource(int i) : data(std::make_unique<int>(i)) {}
  Resource(Resource &&) noexcept = default;
  Resource(const Resource &) = delete;
  Resource &operator=(Resource &&) = delete;
  Resource &operator=(const Resource &) = delete;
};

int main() {
  Resource a(1), b(2);
  lcpp::swap(a, b);
  lcpp::swap(a, a);
  if (*a.data != 2 || *b.data != 1)
    return 1;
  int x = 3, y = 4;
  auto p = &x;
  auto q = &y;
  lcpp::swap(p, q);
  if (p != &y || q != &x)
    return 2;
  auto first = lease::access::make_rw(x);
  auto second = lease::access::make_rw(y);
  lcpp::swap(first, second);
  if (lease::access::value(first) != 4 || x != 3)
    return 3;
  std::vector<int> u{1}, v{2};
  lcpp::swap(u, v);
  return u.front() != 2 || v.front() != 1;
}
