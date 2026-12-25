#include "check.hpp"
#include <clang/Analysis/CFG.h>
#include <deque>
namespace limited {
namespace {
using Binding = const VarDecl *;
Binding variable(const Expr *e) {
  if (!e)
    return nullptr;
  auto *ref = dyn_cast<DeclRefExpr>(e->IgnoreParenImpCasts());
  return ref ? dyn_cast<VarDecl>(ref->getDecl()) : nullptr;
}
struct Fact {
  SourceLocation origin;
  bool maybe;
  bool operator==(const Fact &b) const { return origin == b.origin && maybe == b.maybe; }
};
// No entry means live. Reachability is tracked separately.
using State = std::map<Binding, Fact>;
void merge(State &into, const State &other) {
  for (auto &[v, f] : into)
    if (!other.count(v))
      f.maybe = true;
  for (auto [v, f] : other) {
    auto [it, added] = into.emplace(v, f);
    auto &old = it->second;
    old.maybe |= added || f.maybe;
    if (f.origin.getRawEncoding() < old.origin.getRawEncoding())
      old.origin = f.origin;
  }
}

struct Analysis {
  Check &check;
  FunctionDecl *fn;
  std::map<const Stmt *, Binding> consumes;
  std::set<const Expr *> writes;
  std::set<const Stmt *> evaluated;
  std::vector<std::vector<const Expr *>> arguments;
  bool unsupported = false;

  void consume(const CallExpr *call, const Expr *arg) {
    auto v = variable(arg);
    if (!v || !v->hasLocalStorage() || v->getDeclContext() != fn || v->getType()->isReferenceType() ||
        v->getType().isConstQualified() || v->getType().isVolatileQualified() || v->isInitCapture()) {
      check.report(
          call->getExprLoc(), "LCPP104",
          "consume a whole mutable local or value parameter; use a named extraction operation for storage");
      return;
    }
    consumes[call] = v;
  }
  void inspect(const Stmt *s) {
    evaluated.insert(s);
    if (isa<CXXTryStmt, CoroutineBodyStmt>(s))
      unsupported = true;
    if (auto *op = dyn_cast<BinaryOperator>(s)) {
      if (op->isAssignmentOp())
        writes.insert(op->getLHS()->IgnoreParenImpCasts());
      if (!op->isLogicalOp() && op->getOpcode() != BO_Comma)
        arguments.push_back({op->getLHS(), op->getRHS()});
    }
    if (auto *init = dyn_cast<CXXConstructExpr>(s);
        init && init->getNumArgs() > 1 && !init->isListInitialization())
      arguments.emplace_back(init->arg_begin(), init->arg_end());
    auto *c = dyn_cast<CallExpr>(s);
    if (!c)
      return;
    if (c->getNumArgs() > 1)
      arguments.emplace_back(c->arg_begin(), c->arg_end());
    auto *f = c->getDirectCallee();
    if (!f)
      return;
    if (check.primitive(f))
      consume(c, c->getArg(0));
    else if (!check.business(f->getLocation())) {
      if (auto *m = dyn_cast<CXXMemberCallExpr>(c); m && f->getNameAsString() == "downgrade") {
        auto *parent = m->getMethodDecl()->getParent();
        auto *spec = dyn_cast<ClassTemplateSpecializationDecl>(parent);
        if (spec && name(spec->getSpecializedTemplate()) == "lease::access::proxy")
          consume(c, m->getImplicitObjectArgument());
      } else if (name(f) == "lease::access::enable_shared" && c->getNumArgs() == 1)
        consume(c, c->getArg(0));
    }
  }

  // A CFG chooses an order even when C++ lets the compiler pick either order.
  void collect(const Stmt *s, std::set<Binding> &reads, std::set<Binding> &moves) {
    if (!s)
      return;
    if (evaluated.count(s)) {
      if (auto *r = dyn_cast<DeclRefExpr>(s))
        reads.insert(variable(r));
      if (auto it = consumes.find(s); it != consumes.end())
        moves.insert(it->second);
    }
    for (auto *sub : s->children())
      collect(sub, reads, moves);
  }
  void conflicts() {
    for (auto &args : arguments) {
      std::set<Binding> reads, moves;
      for (auto *arg : args) {
        std::set<Binding> r, m;
        collect(arg, r, m);
        for (auto v : r)
          if (moves.count(v) || (m.count(v) && reads.count(v)))
            check.report(arg->getExprLoc(), "LCPP105",
                         "conflicting uses of '" + v->getNameAsString() +
                             "' across operands; split the expression");
        reads.insert(r.begin(), r.end());
        moves.insert(m.begin(), m.end());
      }
    }
  }
  State transfer(const CFGBlock *block, State state, bool diagnose) {
    for (auto element : *block) {
      auto stmt = element.getAs<CFGStmt>();
      if (!stmt)
        continue;
      auto *s = stmt->getStmt();
      if (auto *decl = dyn_cast<DeclStmt>(s))
        for (auto *d : decl->decls())
          if (auto *v = dyn_cast<VarDecl>(d))
            state.erase(v);
      if (diagnose)
        if (auto *r = dyn_cast<DeclRefExpr>(s)) {
          auto v = variable(r);
          auto it = state.find(v);
          if (it != state.end()) {
            bool assignment = writes.count(r);
            const auto &fact = it->second;
            auto code = assignment ? "LCPP103" : fact.maybe ? "LCPP102" : "LCPP101";
            std::string why = assignment   ? "cannot assign to consumed binding "
                              : fact.maybe ? "possibly consumed binding "
                                           : "use of consumed binding ";
            if (check.report(r->getLocation(), code, why + "'" + v->getNameAsString() + "'"))
              check.note(fact.origin, "binding consumed here");
          }
        }
      if (auto it = consumes.find(s); it != consumes.end())
        state[it->second] = {s->getBeginLoc(), false};
    }
    return state;
  }
  void run() {
    CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    options.AddInitializers = true;
    auto cfg = CFG::buildCFG(fn, fn->getBody(), &check.ctx, options);
    if (!cfg) {
      check.report(fn->getLocation(), "LCPP106", "cannot build control-flow graph");
      return;
    }
    for (auto *block : *cfg) {
      if (isa_and_nonnull<CXXTryStmt>(block->getTerminatorStmt()))
        unsupported = true;
      for (auto e : *block)
        if (auto st = e.getAs<CFGStmt>())
          inspect(st->getStmt());
    }
    if (consumes.empty())
      return;
    if (unsupported || isa<CoroutineBodyStmt>(fn->getBody())) {
      check.report(fn->getLocation(), "LCPP106",
                   "consumption across exceptions or suspension is unsupported");
      return;
    }
    conflicts();
    std::map<const CFGBlock *, State> inputs;
    std::deque<const CFGBlock *> work{&cfg->getEntry()};
    inputs[work.front()] = {};
    while (!work.empty()) {
      auto *block = work.front();
      work.pop_front();
      State out = transfer(block, inputs.at(block), false);
      for (const CFGBlock *succ : block->succs()) {
        if (!succ)
          continue;
        auto [it, fresh] = inputs.emplace(succ, out);
        if (!fresh) {
          State old = it->second;
          merge(it->second, out);
          if (old == it->second)
            continue;
        }
        work.push_back(succ);
      }
    }
    for (auto &[b, input] : inputs)
      transfer(b, input, true);
  }
};
} // namespace
void Check::flow(FunctionDecl *fn) { Analysis{*this, fn}.run(); }
} // namespace limited
