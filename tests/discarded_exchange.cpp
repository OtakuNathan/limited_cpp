#include <string>
#include <utility>

std::string take(std::string *slot) {
  return std::exchange(*slot, {});
}

void reset(std::string *slot) {
  std::exchange(*slot, {}); // LCPP019. To clear the string, use slot->clear().
}
