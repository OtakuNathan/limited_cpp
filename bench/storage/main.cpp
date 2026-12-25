#include "storage.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>

using experiment::storage;
using Native = std::unique_ptr<unsigned>;
struct Resource {
  Native data;
  explicit Resource(unsigned x) : data(new unsigned(x)) {}
  Resource(Resource &&) noexcept = default;
  Resource &operator=(Resource &&) = delete;
};
using Wrapped = storage<Resource>;
static_assert(sizeof(Wrapped) == sizeof(Native) && alignof(Wrapped) == alignof(Native), "layout");
static_assert(!std::is_copy_constructible<Wrapped>::value && !std::is_move_assignable<Resource>::value,
              "contract");
static void check(bool x) {
  if (!x)
    std::abort();
}
static unsigned key(const Native &x) { return *x; }
static unsigned key(const Wrapped &x) { return *x.value.data; }
template <class T> T make(unsigned x);
template <> Native make(unsigned x) { return Native(new unsigned(x)); }
template <> Wrapped make(unsigned x) { return Wrapped(Resource(x)); }

struct alignas(64) Counted {
  static int live, allocated, destroyed;
  int *p;
  explicit Counted(int x) : p(new int(x)) {
    ++live;
    ++allocated;
  }
  Counted(Counted &&v) noexcept : p(v.p) {
    v.p = nullptr;
    ++live;
  }
  ~Counted() {
    --live;
    if (p)
      ++destroyed;
    delete p;
  }
};
int Counted::live = 0, Counted::allocated = 0, Counted::destroyed = 0;
static_assert(alignof(storage<Counted>) == 64 && sizeof(storage<Counted>) == sizeof(Counted),
              "alignment");

static void lifetime() {
  storage<Counted> a(Counted(1)), b(Counted(2));
  auto *self = &a;
  a = std::move(*self);
  check(*a.value.p == 1);
  a = std::move(b);
  check(*a.value.p == 2 && !b.value.p && Counted::live == 2);
}
template <class C, bool order> unsigned run(unsigned n) {
  using T = typename C::value_type;
  C a;
  for (unsigned i = 0; i < 256; ++i)
    a.push_back(make<T>((i * 73) % 256));
  auto less = [](const T &x, const T &y) { return key(x) < key(y); };
  unsigned h = 1;
  while (n--) {
    auto i = 64 + (n & 63);
    T tmp = std::move(a[i]);
    a.erase(a.begin() + i);
    a.insert(a.begin() + i + 7, std::move(tmp));
    if (order) {
      std::sort(a.begin(), a.end(), less);
      std::make_heap(a.begin(), a.end(), less);
      std::pop_heap(a.begin(), a.end(), less);
      std::push_heap(a.begin(), a.end(), less);
    }
    h = h * 33 + key(a[i]);
  }
  for (auto &x : a)
    h = h * 33 + key(x);
  return h;
}
volatile unsigned sink;
using Run = unsigned (*)(unsigned);
double measure(Run fn, unsigned n) {
  auto start = std::chrono::steady_clock::now();
  sink = fn(n);
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
}
void compare(const char *label, Run a, Run b) {
  unsigned n = 8;
  while (n < 1u << 23 && measure(a, n) * n < 2000000)
    n *= 2;
  check(a(n) == b(n));
  for (int i = 0; i < 13; ++i) {
    double x, y;
    if (i % 2) {
      x = measure(a, n);
      y = measure(b, n);
    } else {
      y = measure(b, n);
      x = measure(a, n);
    }
    std::printf("%s,%d,%u,%.6f,%.6f\n", label, i, n, x, y);
  }
}
int main() {
  lifetime();
  check(!Counted::live && Counted::allocated == 2 && Counted::destroyed == 2);
  std::puts("case,pair,iterations,base_ns,test_ns");
  compare("vector", run<std::vector<Native>, false>, run<std::vector<Wrapped>, false>);
  compare("deque", run<std::deque<Native>, false>, run<std::deque<Wrapped>, false>);
  compare("sort_heap", run<std::vector<Native>, true>, run<std::vector<Wrapped>, true>);
}
