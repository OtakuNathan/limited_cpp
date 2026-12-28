#pragma once

int process(int value) noexcept;

namespace metrics {
#ifdef EXAMPLE_METRICS
void count_process() noexcept;
#else
inline void count_process() noexcept {}
#endif
} // namespace metrics
