#include <limited_cpp/unsafe.hpp>
#include <cstdint>

// Inspect the representation of a live object without changing its lifetime.
int main() {
  std::uint32_t word = 0x01010101u;
  auto bytes = lcpp::unsafe_reinterpret_cast<const unsigned char *>(&word);
  auto original = lcpp::unsafe_reinterpret_cast<const std::uint32_t *>(bytes);
  return bytes[sizeof(word) - 1] != 1 || original != &word;
}
