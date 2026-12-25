#include <flow/flow.h>
#include <lease.hpp>
#include <limited_cpp/move.hpp>
#include <memory/inplace_t.h>

#define SM_DEF "jacquard/review.inc"
#include <jacquard/machine.hpp>

namespace la = lease::access;
namespace ff = flux_foundry;

struct Decision {
  int score;
  bool verified;
};

struct ReviewFlow : jacquard::Review::Machine<ReviewFlow, jacquard::PointerAccess> {
  int threshold = 60;
  int final_score = 0;
  int rejected_events = 0;

  template <Event Ev>
  using payload_type = typename std::conditional<Ev == Event::Decide, Decision, void>::type;

  struct PassGuard {
    bool operator()(guard_t<State::Reviewing, Event::Decide, State::Approved>,
                    GuardArg self, PayloadArg<Decision> d) const noexcept {
      return d->verified && d->score >= self->threshold;
    }
  };
  struct FailGuard {
    bool operator()(guard_t<State::Reviewing, Event::Decide, State::Rejected>,
                    GuardArg self, PayloadArg<Decision> d) const noexcept {
      return d->verified && d->score >= 0 &&
             d->score < self->threshold;
    }
  };
  struct OnSubmit {
    bool operator()(trans_t<State::Draft, Event::Submit, State::Reviewing>,
                    TransArg) const noexcept {
      return true;
    }
  };
  struct OnDecide {
    template <State T>
    bool operator()(trans_t<State::Reviewing, Event::Decide, T>,
                    TransArg self, PayloadArg<Decision> d) const noexcept {
      self->final_score = d->score;
      return true;
    }
  };
  struct OnCancel {
    template <State F>
    bool operator()(trans_t<F, Event::Cancel, State::Cancelled>,
                    TransArg) const noexcept {
      return true;
    }
  };
  struct OnIllegal {
    void operator()(illegal_t, TransArg self) const noexcept {
      ++self->rejected_events;
    }
  };

  using Hooks = jacquard::overload<PassGuard, FailGuard, OnSubmit, OnDecide, OnCancel, OnIllegal,
                                   jacquard::allow_all>;
};

static_assert(ReviewFlow::validate_rulebook(), "ReviewFlow rulebook must be complete");

struct ScoreReceiver {
  using value_type = ff::result_t<int, ff::flow_async_agg_err_t>;
  int *out;
  bool *ok;
  void emplace(value_type r) noexcept {
    if (r.has_value()) {
      *out = r.value();
      *ok = true;
    }
  }
};

int main() {
  using E = ff::flow_async_agg_err_t;
  ff::inplace_t<ReviewFlow> slot;
  slot.emplace();
  auto machine = slot.steal();

  {
    // Dispatch through an existing writer. Jacquard only borrows callback pointers.
    auto rw = la::make_rw(machine);
    if (!la::access(rw)->dispatch<ReviewFlow::Event::Submit>())
      return 1;
  }
  // Unverified decision must be rejected by both fork guards and trigger OnIllegal.
  if (machine.dispatch<ReviewFlow::Event::Decide>(Decision{95, false}))
    return 2;
  if (machine.state() != ReviewFlow::State::Reviewing || machine.rejected_events != 1)
    return 3;

  // Move the ReviewFlow by value through an FF pipeline using lcpp::move.
  auto bp = ff::make_blueprint<ReviewFlow, E>() |
            ff::then([](ff::result_t<ReviewFlow, E> in) noexcept -> ff::result_t<int, E> {
              if (!in.has_value())
                return ff::result_t<int, E>(ff::error_tag, lcpp::move(in).error());
              auto m = lcpp::move(in).value();
              bool ok = m.dispatch<ReviewFlow::Event::Decide>(Decision{84, true});
              if (!ok || m.state() != ReviewFlow::State::Approved)
                return ff::result_t<int, E>(ff::value_tag, -1);
              return ff::result_t<int, E>(ff::value_tag, m.final_score);
            }) |
            ff::end();

  int score = 0;
  bool ok = false;
  auto run = ff::make_fast_runner_view(bp, ScoreReceiver{&score, &ok});
  if (!run(lcpp::move(machine)))
    return 4;
  return (!ok || score != 84) ? 5 : 0;
}
