#include "process.hpp"

int process(int value) noexcept {
  metrics::count_process();
  return value / 2;
}
