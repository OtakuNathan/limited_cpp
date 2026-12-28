#include "../process.hpp"
#include <thread>

#ifdef EXAMPLE_METRICS
namespace {
thread_local unsigned calls = 0;
}
void metrics::count_process() noexcept { ++calls; }
#endif

// Each worker publishes its own sample before its TLS is destroyed.
struct Sample {
  int result = 0;
  unsigned count = 0;
};

static void run(Sample *out, int n) noexcept {
  for (int i = 0; i < n; ++i)
    out->result += process(42);
#ifdef EXAMPLE_METRICS
  out->count = calls;
#endif
}

int main() {
  Sample a, b;
  std::thread first(run, &a, 2);
  std::thread second(run, &b, 3);
  first.join();
  second.join();
  if (a.result != 42 || b.result != 63)
    return 1;
#ifdef EXAMPLE_METRICS
  return a.count != 2 || b.count != 3 || a.count + b.count != 5;
#else
  return a.count != 0 || b.count != 0;
#endif
}
