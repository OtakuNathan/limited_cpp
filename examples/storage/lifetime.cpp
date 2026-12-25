#include <limited_cpp/defer.hpp>
#include <limited_cpp/storage.hpp>
#include <memory>

struct Item {
  int *destroyed;
  explicit Item(int *counter) noexcept : destroyed(counter) {}
  ~Item() noexcept { ++*destroyed; }
};

// Two different handles may share one pool and its accounting.
struct Pool {
  std::allocator<Item> backing;
  std::size_t outstanding = 0;
};
struct Allocator {
  Pool *pool;
  constexpr bool can_deallocate_from(Allocator source) const noexcept { return pool == source.pool; }
  Item *allocate(std::size_t count) {
    auto base = lcpp::allocate(&pool->backing, count);
    pool->outstanding += count;
    return base;
  }
  void deallocate(Item *base, std::size_t count) noexcept {
    pool->outstanding -= count;
    lcpp::deallocate(&pool->backing, base, count);
  }
};

int main() {
  std::allocator<Item> pool;
  int destroyed = 0;
  auto raw = lcpp::allocate(&pool, 1);
  auto item = lcpp::construct_at(raw, &destroyed);
  if (destroyed != 0)
    return 1;
  lcpp::destroy_at(item);
  if (destroyed != 1)
    return 2;
  lcpp::deallocate(&pool, raw, 1);
  if (destroyed != 1)
    return 3;

  // A block that never held a live object needs no destruction.
  auto unused = lcpp::allocate(&pool, 1);
  lcpp::deallocate(&pool, unused, 1);
  // Only two elements are live. Unwind in reverse order, then free the base.
  {
    auto base = lcpp::allocate(&pool, 4);
    LCPP_DEFER([allocator = &pool, base]() noexcept { lcpp::deallocate(allocator, base, 4); });
    auto second = lcpp::construct_at(base + 1, &destroyed);
    LCPP_DEFER([second]() noexcept { lcpp::destroy_at(second); });
    auto last = ::new (base + 3) Item(&destroyed);
    LCPP_DEFER([last]() noexcept { lcpp::destroy_at(last); });
  }
  if (destroyed != 3)
    return 4;

  Pool shared, other;
  Allocator src{&shared}, dst{&shared}, foreign{&other};
  static_assert(lcpp::can_query_compatibility<Allocator, Allocator>::value, "query required");
  if (!lcpp::can_deallocate_from(dst, src) || lcpp::can_deallocate_from(foreign, src))
    return 5;
  auto block = lcpp::allocate(&src, 2);
  lcpp::deallocate(&dst, block, 2);
  return shared.outstanding != 0;
}
