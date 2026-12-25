#include <flow/flow.h>
#include <lease.hpp>
#include <limited_cpp/move.hpp>
#include <memory/inplace_t.h>

namespace la = lease::access;
namespace ff = flux_foundry;
struct Data {
  int n;
};
using W = la::exclusive_access<Data>;
using R = la::shared_access<Data>;

// Like Pal's OwnerCell, this owner stays at a stable address.
class Cell {
  Data value;
  W writer;

public:
  explicit Cell(int n) : value{n}, writer(la::make_rw(value)) {}
  Cell(const Cell &) = delete;
  Cell(Cell &&) = delete;
  Cell &operator=(const Cell &) = delete;
  R read() { return writer.borrow_ro(); }
  void set(int n) { la::access(writer)->n = n; }
};
int main() {
  Data a{1}, b{2};
  ff::inplace_t<W> box;
  auto first = la::make_rw(a);
  box.emplace(lcpp::move(first));
  auto w = box.steal();
  if (box)
    return 1;
  box.emplace(la::make_rw(b));
  auto other = box.steal();
  la::access(other)->n = 41;
  auto r = w.downgrade();
  auto n = la::value(r).n + la::access(other)->n;

  Cell cell(0);
  cell.set(n);
  int observed = 0;
  auto blueprint = ff::make_blueprint<R, ff::flow_async_agg_err_t>() |
                   ff::transform([p = &observed](R x) noexcept {
                     *p = la::access(x)->n;
                     return *p;
                   }) |
                   ff::end();
  auto run = ff::make_fast_runner_view(blueprint);
  auto result = run(cell.read());
  return !result || observed != 42;
}
