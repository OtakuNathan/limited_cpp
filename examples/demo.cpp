#include <algorithm>
#include <limited_cpp/move.hpp>
#include <memory>
#include <vector>

template <class T> T handoff(T x) { return x; }
int main() {
  auto owner = std::make_unique<int>(42);
  auto result = handoff(lcpp::move(owner));
  int n = *result;
  auto read = [p = &n] { return *p; };
  std::vector<int> values{read(), 7};
  return std::find_if(values.begin(), values.end(), [](int x) { return x == 42; }) == values.end();
}
