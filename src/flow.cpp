#include "effects.hpp"
#include <clang/Analysis/CFG.h>
#include <deque>
#include <optional>
#include <tuple>
namespace limited {
namespace {
using Binding = const VarDecl *;
// A borrow retains its acquisition and first invalidation site. Source sites
// form a finite domain even when a loop repeatedly changes storage.
struct Origin {
  Binding root;
  const CallExpr *borrow, *change;
  const CallExpr *exchange = nullptr;
  // Permission travels with the handle, never with every alias of its root.
  bool leased = false;
  // Cancellation suppresses invocation but keeps the captured values alive.
  bool cancelled = false;
  Origin(Binding v, const CallExpr *b = nullptr, const CallExpr *c = nullptr)
      : root(v), borrow(b), change(c) {}
  bool operator==(const Origin &o) const {
    return root == o.root && borrow == o.borrow && change == o.change && exchange == o.exchange &&
           leased == o.leased && cancelled == o.cancelled;
  }
  bool operator<(const Origin &o) const {
    auto key = [](const Origin &a) {
      return std::make_tuple(a.root->getLocation().getRawEncoding(),
                             a.borrow ? a.borrow->getExprLoc().getRawEncoding() : 0u,
                             a.change ? a.change->getExprLoc().getRawEncoding() : 0u,
                             a.exchange ? a.exchange->getExprLoc().getRawEncoding() : 0u, a.root,
                             a.borrow, a.change, a.exchange, a.leased, a.cancelled);
    };
    return key(*this) < key(o);
  }
};
using Origins = std::set<Origin>;
using OriginMap = std::map<Binding, Origins>;

const Expr *strip(const Expr *e) {
  while (e) {
    e = e->IgnoreParenImpCasts();
    if (auto *c = dyn_cast<ExprWithCleanups>(e)) {
      e = c->getSubExpr();
      continue;
    }
    if (auto *m = dyn_cast<MaterializeTemporaryExpr>(e)) {
      e = m->getSubExpr();
      continue;
    }
    if (auto *b = dyn_cast<CXXBindTemporaryExpr>(e)) {
      e = b->getSubExpr();
      continue;
    }
    break;
  }
  return e;
}

Binding variable(const Expr *e) {
  if (!e)
    return nullptr;
  auto *ref = dyn_cast<DeclRefExpr>(strip(e));
  return ref ? dyn_cast<VarDecl>(ref->getDecl()) : nullptr;
}

bool canCarryOrigin(QualType t) {
  if (t.isNull())
    return false;
  t = t.getNonReferenceType().getCanonicalType();
  return t->isPointerType() || t->isRecordType() || t->isArrayType() || t->isMemberPointerType();
}

bool hasAsyncFlowType(QualType t) {
  if (t.isNull())
    return false;
  std::string s = t.getCanonicalType().getAsString();
  return s.find("flow_via_node") != std::string::npos ||
         s.find("flow_async_node") != std::string::npos || s.find("via_node") != std::string::npos ||
         s.find("await_node") != std::string::npos || s.find("when_all") != std::string::npos ||
         s.find("when_any") != std::string::npos;
}

bool hasEscapeAnnotation(const FunctionDecl *f) {
  if (!f)
    return false;
  for (auto *a : f->specific_attrs<AnnotateAttr>())
    if (a->getAnnotation() == "lcpp.escape")
      return true;
  return false;
}

struct Fact {
  SourceLocation origin;
  bool maybe;
  bool operator==(const Fact &b) const { return origin == b.origin && maybe == b.maybe; }
};

// A pointer to a base subobject permits single-object access. It never
// inherits the array arithmetic of the original derived pointer.
struct View {
  const Expr *range = nullptr;
  const CastExpr *base = nullptr;

  bool operator==(const View &other) const { return range == other.range && base == other.base; }
  void join(View other) {
    auto first = [](auto a, auto b) {
      return !a || (b && b->getExprLoc().getRawEncoding() < a->getExprLoc().getRawEncoding()) ? b : a;
    };
    range = first(range, other.range);
    base = first(base, other.base);
  }
};

// Positions use byte offsets so a reinterpretation can change the stride. Widen differing offsets to
// unknown so pointer induction variables converge without enumerating a whole array.
using Offset = std::optional<int64_t>;
using Positions = std::map<const Expr *, Offset>;

void joinPositions(Positions &dst, const Positions &src) {
  for (auto [site, offset] : src) {
    auto [it, fresh] = dst.emplace(site, offset);
    if (!fresh && it->second != offset)
      it->second.reset();
  }
}

enum Phase : unsigned { Unknown = 0, Raw = 1, Live = 2 };
struct BlockState {
  unsigned initial = Unknown;
  Offset count;
  bool released = false;
  std::map<int64_t, unsigned> elements;

  unsigned at(int64_t i) const {
    auto it = elements.find(i);
    return it == elements.end() ? initial : it->second;
  }
  bool contains(unsigned phase) const {
    if ((initial & phase) && (!count || *count > int64_t(elements.size())))
      return true;
    for (auto [i, value] : elements)
      if (value & phase)
        return true;
    return false;
  }
  void join(const BlockState &other) {
    for (auto &[i, value] : elements)
      value |= other.at(i);
    for (auto [i, value] : other.elements)
      elements.emplace(i, initial | value);
    initial |= other.initial;
    released |= other.released;
    if (count != other.count)
      count.reset();
  }
  bool operator==(const BlockState &b) const {
    return initial == b.initial && count == b.count && released == b.released && elements == b.elements;
  }
};

struct Cleanup {
  const LambdaExpr *body = nullptr;
  std::map<Binding, Positions> captures;
  bool maybe = false;
  bool operator==(const Cleanup &b) const {
    return body == b.body && captures == b.captures && maybe == b.maybe;
  }
};

struct State {
  std::map<Binding, Cleanup> cleanups;
  std::map<Binding, View> views;
  // No entry in consumed means live. Reachability is tracked separately.
  std::map<Binding, Fact> consumed;
  OriginMap origins;
  std::map<Binding, Positions> bases;
  std::map<const Expr *, BlockState> phases;
  // A singleton origin set alone does not prove a unique destination: an
  // alternative path might point outside the function and have no local origin.
  std::map<Binding, Binding> exactTargets;
  bool operator==(const State &b) const {
    return views == b.views && consumed == b.consumed && origins == b.origins &&
           exactTargets == b.exactTargets && bases == b.bases && phases == b.phases &&
           cleanups == b.cleanups;
  }
};

void merge(State &into, const State &other) {
  for (auto &[v, action] : into.cleanups)
    if (!other.cleanups.count(v))
      action.maybe = true;
  for (auto &[v, action] : other.cleanups) {
    auto [it, fresh] = into.cleanups.emplace(v, action);
    auto &dst = it->second;
    dst.maybe |= fresh || action.maybe;
    if (dst.body != action.body)
      dst.body = nullptr;
    for (auto &[binding, pos] : action.captures)
      joinPositions(dst.captures[binding], pos);
  }
  for (auto &[site, phase] : other.phases) {
    auto [it, fresh] = into.phases.emplace(site, phase);
    if (!fresh)
      it->second.join(phase);
  }
  for (auto &[v, pos] : other.bases)
    joinPositions(into.bases[v], pos);
  for (auto [v, info] : other.views)
    into.views[v].join(info);
  for (auto &[v, f] : into.consumed)
    if (!other.consumed.count(v))
      f.maybe = true;
  for (auto [v, f] : other.consumed) {
    auto [it, added] = into.consumed.emplace(v, f);
    auto &old = it->second;
    old.maybe |= added || f.maybe;
    if (f.origin.getRawEncoding() < old.origin.getRawEncoding())
      old.origin = f.origin;
  }
  for (auto it = into.exactTargets.begin(); it != into.exactTargets.end();) {
    auto rhs = other.exactTargets.find(it->first);
    if (rhs == other.exactTargets.end() || rhs->second != it->second)
      it = into.exactTargets.erase(it);
    else
      ++it;
  }
  for (auto &[v, os] : other.origins) {
    auto &dst = into.origins[v];
    dst.insert(os.begin(), os.end());
  }
}

struct Analysis {
  Check &check;
  FunctionDecl *fn;
  std::map<const Stmt *, Binding> consumes;
  std::set<const Expr *> writes;
  std::set<const Expr *> plainAssignLhs;
  enum AccessKind { Dependency, Read, Write, Exchange, Invalidate, Consume };
  struct Access {
    Binding root;
    AccessKind kind;
    SourceLocation loc;
    const FieldDecl *field = nullptr;
    bool indirect = false;
  };
  std::set<const Expr *> fieldBases;
  std::map<const Stmt *, std::vector<Access>> accesses;
  bool hasWrites = false;
  std::vector<std::vector<const Expr *>> arguments;
  std::map<Binding, unsigned> depths;
  mutable std::map<const Type *, bool> independent;
  std::map<const CallExpr *, std::pair<Binding, Binding>> swaps;
  bool unsupported = false;
  bool trackOrigins = false;
  bool trackViews = false;
  bool trackStorage = false;
  bool trackAddresses = false;
  std::set<const Stmt *> addressed;

  bool isLocal(Binding v) const { return v && v->hasLocalStorage() && v->getDeclContext() == fn; }

  void collectDepths(const Stmt *s, unsigned depth) {
    if (!s || isa<LambdaExpr>(s))
      return;
    if (auto *decl = dyn_cast<DeclStmt>(s)) {
      for (auto *d : decl->decls())
        if (auto *v = dyn_cast<VarDecl>(d))
          if (isLocal(v))
            depths[v] = depth;
      return;
    }
    unsigned next = depth;
    if (s != fn->getBody() &&
        isa<CompoundStmt, IfStmt, ForStmt, WhileStmt, DoStmt, SwitchStmt, CXXForRangeStmt>(s))
      next = depth + 1;
    for (auto *sub : s->children())
      collectDepths(sub, next);
  }

  static bool protectedStorage(Binding v) {
    if (!v || !v->hasGlobalStorage())
      return false;
    auto t = v->getType();
    return v->getTLSKind() != VarDecl::TLS_None || !t.isConstQualified() ||
           (t->isPointerType() && !t->getPointeeType().isConstQualified());
  }

  // Include persistent storage for borrow sources only. A write to it is
  // still an escape from the function, not an update of a local binding.
  Binding directBaseLocal(const Expr *e, bool includePersistent = false) const {
    while (e) {
      e = strip(e);
      if (auto *r = dyn_cast<DeclRefExpr>(e)) {
        auto v = dyn_cast<VarDecl>(r->getDecl());
        return isLocal(v) || (includePersistent && protectedStorage(v)) ? v : nullptr;
      }
      if (auto *m = dyn_cast<MemberExpr>(e)) {
        if (m->isArrow())
          return nullptr;
        e = m->getBase();
        continue;
      }
      if (auto *sub = dyn_cast<ArraySubscriptExpr>(e)) {
        if (!sub->getBase()->IgnoreParenImpCasts()->getType()->isArrayType())
          return nullptr;
        e = sub->getBase();
        continue;
      }
      if (auto *op = dyn_cast<CXXOperatorCallExpr>(e);
          op && op->getOperator() == OO_Subscript && op->getNumArgs() > 0) {
        e = op->getArg(0);
        continue;
      }
      break;
    }
    return nullptr;
  }

  Binding exactTarget(const Expr *e, const State &state) const {
    e = strip(e);
    if (auto v = variable(e)) {
      auto it = state.exactTargets.find(v);
      return it == state.exactTargets.end() ? nullptr : it->second;
    }
    Binding target = nullptr;
    if (auto *u = dyn_cast<UnaryOperator>(e); u && u->getOpcode() == UO_AddrOf)
      target = variable(u->getSubExpr());
    if (auto *c = dyn_cast<CallExpr>(e); c && addressOfCall(c->getDirectCallee()) && c->getNumArgs())
      target = variable(c->getArg(0));
    return isLocal(target) && target->getType()->isPointerType() ? target : nullptr;
  }

  bool independentValue(QualType t) const {
    t = check.ctx.getBaseElementType(t.getCanonicalType());
    if (!t->isRecordType())
      return t->isArithmeticType() || t->isEnumeralType();
    auto [it, fresh] = independent.emplace(t.getTypePtr(), false);
    if (!fresh)
      return it->second;
    auto *r = t->getAsCXXRecordDecl();
    if (!r || !(r = r->getDefinition()) || r->isLambda() || r->isUnion())
      return false;
    auto kind = standardType(r);
    if (kind == "vector" || kind == "basic_string" || kind == "array" || kind == "deque") {
      auto &args = cast<ClassTemplateSpecializationDecl>(r)->getTemplateArgs();
      if (kind != "array" &&
          standardType(args[kind == "basic_string" ? 2 : 1].getAsType()->getAsCXXRecordDecl()) !=
              "allocator")
        return false;
      return it->second = independentValue(args[0].getAsType());
    }
    if (!r->isAggregate() || !r->isTriviallyCopyable())
      return false;
    for (auto &b : r->bases())
      if (!independentValue(b.getType()))
        return false;
    for (auto *f : r->fields())
      if (!independentValue(f->getType()))
        return false;
    return it->second = true;
  }

  mutable std::map<const CallExpr *, Effect> effects;
  Effect effect(const CallExpr *c) const {
    auto [it, fresh] = effects.emplace(c, Effect::Unknown);
    if (fresh)
      it->second = classify(c);
    return it->second;
  }
  Effect classify(const CallExpr *c) const {
    auto *f = c->getDirectCallee();
    if (!f)
      return Effect::Unknown;
    if (check.unsafeCast(f))
      return Effect::PreserveOrigin;
    if (check.exchange(f))
      return Effect::Exchange;
    if (check.primitive(f))
      return Effect::Consume;
    if (!check.business(f->getLocation())) {
      if (auto *m = dyn_cast<CXXMemberCallExpr>(c); m && f->getNameAsString() == "downgrade") {
        auto *spec = dyn_cast<ClassTemplateSpecializationDecl>(m->getMethodDecl()->getParent());
        if (spec && name(spec->getSpecializedTemplate()) == "lease::access::proxy")
          return Effect::Consume;
      }
      if (name(f) == "lease::access::enable_shared" && c->getNumArgs() == 1)
        return Effect::Consume;
    }
    if (hasEscapeAnnotation(f))
      return Effect::Escape;
    if (auto m = methodEffect(dyn_cast<CXXMethodDecl>(f)); m != Effect::Unknown)
      return m;
    auto q = name(f);
    if (q == "lease::access::access" && c->getNumArgs())
      return f->getParamDecl(0)->getType()->isPointerType() || !c->getType()->isPointerType()
                 ? Effect::PreserveOrigin
                 : Effect::BorrowBinding;
    if (q == "lease::access::make_rw" || q == "lease::access::make_ro" || addressOfCall(f))
      return Effect::BorrowBinding;
    if (q == "lease::access::value")
      return independentValue(c->getType()) ? Effect::IndependentValue : Effect::PreserveOrigin;
    if (isAsyncEscapeCall(c))
      return Effect::Escape;
    return Effect::Unknown;
  }

  Origins storageOrigins(const CallExpr *c, const OriginMap &omap) const {
    auto *obj = receiver(c);
    if (!obj)
      return {};
    if (obj->getType()->isPointerType()) {
      Origins out;
      for (auto o : exprOrigins(obj, omap))
        out.insert(Origin(o.root, c, o.change));
      return out;
    }
    if (auto v = directBaseLocal(obj, true))
      return {Origin(v, c)};
    if (auto *u = dyn_cast<UnaryOperator>(strip(obj)); u && u->getOpcode() == UO_Deref) {
      Origins out;
      for (auto o : exprOrigins(u->getSubExpr(), omap))
        out.insert(Origin(o.root, c, o.change));
      return out;
    }
    return exprOrigins(obj, omap);
  }

  // The storage denoted by an lvalue is distinct from the value read from it.
  Origins addressOrigins(const Expr *e, const OriginMap &omap) const {
    if (auto *c = dyn_cast<CallExpr>(strip(e)); c && effect(c) == Effect::BorrowStorage)
      return storageOrigins(c, omap);
    e = strip(e);
    if (auto v = variable(e); isLocal(v) || protectedStorage(v))
      return {v};
    if (auto *op = dyn_cast<CXXOperatorCallExpr>(e);
        op && op->getOperator() == OO_Star && op->getNumArgs() == 1)
      return exprOrigins(op->getArg(0), omap);
    if (auto *u = dyn_cast<UnaryOperator>(e); u && u->getOpcode() == UO_Deref)
      return exprOrigins(u->getSubExpr(), omap);
    if (auto *m = dyn_cast<MemberExpr>(e))
      return m->isArrow() ? exprOrigins(m->getBase(), omap) : addressOrigins(m->getBase(), omap);
    if (auto *sub = dyn_cast<ArraySubscriptExpr>(e))
      return exprOrigins(sub->getBase(), omap);
    if (auto v = directBaseLocal(e))
      return {v};
    if (auto *co = dyn_cast<ConditionalOperator>(e)) {
      auto out = addressOrigins(co->getTrueExpr(), omap);
      auto other = addressOrigins(co->getFalseExpr(), omap);
      out.insert(other.begin(), other.end());
      return out;
    }
    return exprOrigins(e, omap);
  }

  // Follow one edge per pointer load. Copy the targets now, so later writes
  // to the intermediate pointer cannot change a previously loaded value.
  Origins loadPointer(const Expr *base, QualType type, const OriginMap &omap) const {
    Origins out;
    for (auto origin : exprOrigins(base, omap)) {
      auto v = origin.root;
      auto stored = check.ctx.getBaseElementType(v->getType());
      if (check.ctx.hasSameUnqualifiedType(stored, type)) {
        if (auto it = omap.find(v); it != omap.end())
          out.insert(it->second.begin(), it->second.end());
        else if (protectedStorage(v))
          out.insert(origin);
      } else {
        // Aggregate storage is tracked as a whole.
        out.insert(origin);
      }
    }
    return out;
  }

  Origins exprOrigins(const Expr *e, const OriginMap &omap) const {
    auto origins = collectOrigins(e, omap);
    if (origins.empty())
      return origins;
    // A copied payload can still contain pointers. Only the handle carries permission.
    bool extracted = e->getType()->isPointerType();
    if (auto *call = dyn_cast<CallExpr>(strip(e))) {
      auto *f = call->getDirectCallee();
      if (f && name(f) == "lease::access::value")
        extracted = true;
      if (auto *mc = dyn_cast<CXXMemberCallExpr>(call);
          mc && f && f->getNameAsString() == "clone" &&
          isLeaseTemplate(mc->getImplicitObjectArgument()->getType(), "lease::access::proxy"))
        extracted = true;
    }
    if (extracted &&
        std::any_of(origins.begin(), origins.end(), [](const Origin &o) { return o.leased; })) {
      Origins raw;
      for (auto o : origins) {
        o.leased = false;
        raw.insert(o);
      }
      return raw;
    }
    return origins;
  }

  Origins collectOrigins(const Expr *e, const OriginMap &omap) const {
    Origins out;
    if (!e)
      return out;
    // Keep a pointer's dependencies through a direct integer-address round trip.
    // Numeric snapshots unrelated to addresses remain independent.
    if (trackAddresses && e->getType()->isIntegerType()) {
      if (auto v = variable(e)) {
        auto it = omap.find(v);
        if (it != omap.end() && v->getType()->isIntegerType())
          return it->second;
      }
      if (auto *call = dyn_cast<CallExpr>(strip(e));
          call && call->getNumArgs() && check.unsafeCast(call->getDirectCallee()))
        return exprOrigins(call->getArg(0), omap);
      if (auto *b = dyn_cast<BinaryOperator>(strip(e)); b && b->isAdditiveOp() &&
                                                        b->getLHS()->getType()->isIntegerType() &&
                                                        b->getRHS()->getType()->isIntegerType()) {
        out = exprOrigins(b->getLHS(), omap);
        auto right = exprOrigins(b->getRHS(), omap);
        out.insert(right.begin(), right.end());
        return out;
      }
    }
    if (!canCarryOrigin(e->getType()) || independentValue(e->getType()))
      return out;
    if (auto *ice = dyn_cast<ImplicitCastExpr>(e->IgnoreParens())) {
      if (ice->getCastKind() == CK_ArrayToPointerDecay)
        return addressOrigins(ice->getSubExpr(), omap);
      if (ice->getCastKind() == CK_NoOp)
        return exprOrigins(ice->getSubExpr(), omap);
    }
    e = strip(e);
    if (auto *u = dyn_cast<UnaryOperator>(e)) {
      if (u->getOpcode() == UO_AddrOf)
        return addressOrigins(u->getSubExpr(), omap);
      if (u->getOpcode() == UO_Deref && u->getType()->isPointerType())
        return loadPointer(u->getSubExpr(), u->getType(), omap);
      return exprOrigins(u->getSubExpr(), omap);
    }
    if (auto *r = dyn_cast<DeclRefExpr>(e)) {
      if (auto v = dyn_cast<VarDecl>(r->getDecl())) {
        if (auto it = omap.find(v); it != omap.end())
          out.insert(it->second.begin(), it->second.end());
        else if (protectedStorage(v) &&
                 (v->getType()->isPointerType() ||
                  (v->getType()->isRecordType() && v->getType()->isAggregateType())))
          out.insert(v);
      }
      return out;
    }
    if (auto *m = dyn_cast<MemberExpr>(e))
      return exprOrigins(m->getBase(), omap);
    if (auto *lam = dyn_cast<LambdaExpr>(e)) {
      for (auto *init : lam->capture_inits()) {
        auto sub = exprOrigins(init, omap);
        out.insert(sub.begin(), sub.end());
      }
      for (auto &cap : lam->captures()) {
        if (cap.capturesVariable()) {
          if (auto *v = dyn_cast_or_null<VarDecl>(cap.getCapturedVar()))
            if (auto it = omap.find(v); it != omap.end())
              out.insert(it->second.begin(), it->second.end());
        }
      }
      return out;
    }
    if (auto *il = dyn_cast<InitListExpr>(e)) {
      for (auto *init : il->inits()) {
        auto sub = exprOrigins(init, omap);
        out.insert(sub.begin(), sub.end());
      }
      return out;
    }
    if (auto *ctor = dyn_cast<CXXConstructExpr>(e)) {
      for (auto *arg : ctor->arguments()) {
        auto sub = exprOrigins(arg, omap);
        out.insert(sub.begin(), sub.end());
      }
      return out;
    }
    if (auto *c = dyn_cast<CallExpr>(e)) {
      auto *f = c->getDirectCallee();
      if (name(f) == "lcpp::allocate")
        return {};
      if ((name(f) == "lcpp::construct_at" || name(f) == "std::construct_at") && c->getNumArgs())
        return exprOrigins(c->getArg(0), omap);
      auto action = effect(c);
      if ((action == Effect::BorrowStorage || action == Effect::InvalidateStorage) && !c->isGLValue() &&
          f->getNameAsString() != "release")
        return storageOrigins(c, omap);
      if (addressOfCall(f) && c->getNumArgs() == 1)
        return addressOrigins(c->getArg(0), omap);
      if (action == Effect::BorrowBinding && c->getNumArgs()) {
        out = addressOrigins(c->getArg(0), omap);
        if (!check.business(f->getLocation()) && isLeaseTemplate(c->getType(), "lease::access::proxy") &&
            (name(f) == "lease::access::make_ro" || name(f) == "lease::access::make_rw")) {
          Origins handles;
          for (auto origin : out) {
            origin.leased = true;
            handles.insert(origin);
          }
          return handles;
        }
      }
      if (auto *mc = dyn_cast<CXXMemberCallExpr>(c)) {
        auto sub = exprOrigins(mc->getImplicitObjectArgument(), omap);
        out.insert(sub.begin(), sub.end());
      }
      for (auto *arg : c->arguments()) {
        auto sub = exprOrigins(arg, omap);
        out.insert(sub.begin(), sub.end());
      }
      return out;
    }
    if (auto *bo = dyn_cast<BinaryOperator>(e)) {
      if (bo->getOpcode() == BO_Comma)
        return exprOrigins(bo->getRHS(), omap);
      auto l = exprOrigins(bo->getLHS(), omap);
      auto r = exprOrigins(bo->getRHS(), omap);
      out.insert(l.begin(), l.end());
      out.insert(r.begin(), r.end());
      return out;
    }
    if (auto *co = dyn_cast<ConditionalOperator>(e)) {
      auto t = exprOrigins(co->getTrueExpr(), omap);
      auto f = exprOrigins(co->getFalseExpr(), omap);
      out.insert(t.begin(), t.end());
      out.insert(f.begin(), f.end());
      return out;
    }
    if (auto *cast = dyn_cast<ExplicitCastExpr>(e))
      return exprOrigins(cast->getSubExpr(), omap);
    if (auto *sub = dyn_cast<ArraySubscriptExpr>(e)) {
      if (sub->getType()->isPointerType())
        return loadPointer(sub->getBase(), sub->getType(), omap);
      return exprOrigins(sub->getBase(), omap);
    }
    return out;
  }

  void reportEscape(SourceLocation loc, const Origins &os, llvm::StringRef reason, bool async = false) {
    auto it = std::find_if(os.begin(), os.end(), [&](const Origin &o) {
      return !o.leased || !protectedStorage(o.root) ||
             (async && o.root->getTLSKind() != VarDecl::TLS_None);
    });
    if (it == os.end())
      return;
    Binding first = it->root;
    if (protectedStorage(first)) {
      bool tls = first->getTLSKind() != VarDecl::TLS_None;
      std::string what = it->leased ? "thread-affine Lease from " : "raw borrow of ";
      what += tls ? "thread-local storage '" : "static storage '";
      if (check.report(loc, "LCPP013", what + first->getNameAsString() + "' " + reason.str())) {
        check.note(first->getLocation(), "storage declared here");
        if (it->borrow)
          check.note(it->borrow->getExprLoc(), "internal storage borrowed here",
                     it->borrow->getSourceRange());
        check.note(
            loc,
            it->leased
                ? "Acquire the destination thread's Lease after the handoff or send independent data."
                : "Return an independent snapshot or expose access through a Lease. Keep TLS "
                  "permissions on the owning thread.");
      }
      return;
    }
    if (check.report(loc, "LCPP107",
                     "local address or lease derived from '" + first->getNameAsString() + "' " +
                         reason.str())) {
      if (auto *borrow = it->borrow)
        check.note(borrow->getExprLoc(), "storage borrowed through " + name(borrow->getDirectCallee()));
      check.note(first->getLocation(), "local binding declared here");
    }
  }

  bool isAsyncEscapeCall(const CallExpr *c) const {
    auto *f = c->getDirectCallee();
    if (!f)
      return false;
    auto q = name(f);
    if (q == "flux_foundry::via" || q == "flux_foundry::await" || q == "flux_foundry::await_when_all" ||
        q == "flux_foundry::await_when_any" || q == "flux_foundry::await_when_all_fast" ||
        q == "flux_foundry::await_when_any_fast")
      return true;
    if (auto *op = dyn_cast<CXXOperatorCallExpr>(c);
        op && q.find("flux_foundry::") == 0 && op->getOperator() == OO_Pipe && op->getNumArgs() == 2) {
      if (hasAsyncFlowType(op->getArg(0)->getType()) || hasAsyncFlowType(op->getArg(1)->getType()))
        return true;
    }
    if (auto *mc = dyn_cast<CXXMemberCallExpr>(c); mc && f->getIdentifier()) {
      if (f->getName() == "dispatch") {
        auto p = name(mc->getMethodDecl()->getParent());
        if (p.find("flux_foundry::") != std::string::npos)
          return true;
      }
    }
    return false;
  }

  bool isContainerMutator(const CXXMemberCallExpr *mc) const {
    auto *f = mc->getDirectCallee();
    if (!f || !f->getIdentifier())
      return false;
    auto *parent = mc->getMethodDecl()->getParent();
    if (methodEffect(mc->getMethodDecl()) != Effect::InvalidateStorage &&
        name(parent).find("flux_foundry::") != 0)
      return false;
    if (independentValue(parent->getTypeForDecl()->getCanonicalTypeInternal()))
      return false;
    auto mn = f->getName();
    return mn == "emplace" || mn == "emplace_back" || mn == "push_back" || mn == "push_front" ||
           mn == "insert" || mn == "assign" || mn == "reset";
  }

  void consume(const CallExpr *call, const Expr *arg) {
    auto v = variable(arg);
    if (!isLocal(v) || v->getType()->isReferenceType() || v->getType().isConstQualified() ||
        v->getType().isVolatileQualified() || v->isInitCapture()) {
      check.report(call->getExprLoc(), "LCPP104",
                   "consume a whole mutable local or value parameter; use a named extraction operation "
                   "for storage");
      return;
    }
    consumes[call] = v;
  }

  void checkAdoption(const Expr *p, const State &state) {
    for (auto origin : exprOrigins(p, state.origins)) {
      if (!origin.borrow && !origin.leased && !isLocal(origin.root) &&
          origin.root->getType()->isPointerType())
        continue;
      if (check.report(p->getExprLoc(), "LCPP016",
                       "unique_ptr cannot adopt a borrow of '" + origin.root->getNameAsString() + "'")) {
        if (origin.borrow)
          check.note(origin.borrow->getExprLoc(), "storage borrowed here",
                     origin.borrow->getSourceRange());
        else
          check.note(origin.root->getLocation(), "borrowed object declared here");
      }
      break;
    }
  }

  void inspect(const Stmt *s) {
    if (adoptedPointer(s))
      trackOrigins = true;
    if (auto *u = dyn_cast<UnaryOperator>(s); u && u->getOpcode() == UO_AddrOf)
      addressed.insert(strip(u->getSubExpr()));
    if (isa<CXXNewExpr, CXXDeleteExpr>(s))
      trackStorage = trackOrigins = true;
    bool ordered = check.ctx.getLangOpts().CPlusPlus17;
    if (auto *m = dyn_cast<MemberExpr>(s);
        m && !m->isArrow() && isa<FieldDecl>(m->getMemberDecl()) && variable(m->getBase()))
      fieldBases.insert(strip(m->getBase()));
    if (auto *u = dyn_cast<UnaryOperator>(s); u && u->isIncrementDecrementOp())
      hasWrites = true;
    if (auto *sub = dyn_cast<ArraySubscriptExpr>(s); sub && !ordered)
      arguments.push_back({sub->getLHS(), sub->getRHS()});
    if (auto *ref = dyn_cast<DeclRefExpr>(s); ref && protectedStorage(variable(ref)))
      trackOrigins = true;
    if (auto *cast = dyn_cast<CastExpr>(s); cast && isBasePointerCast(cast))
      trackViews = trackOrigins = true;
    if (isa<CXXTryStmt, CoroutineBodyStmt>(s))
      unsupported = true;
    if (auto *u = dyn_cast<UnaryOperator>(s); u && u->getOpcode() == UO_AddrOf)
      if (directBaseLocal(u->getSubExpr()))
        trackOrigins = true;
    if (auto *ice = dyn_cast<ImplicitCastExpr>(s); ice && ice->getCastKind() == CK_ArrayToPointerDecay)
      if (directBaseLocal(ice->getSubExpr()))
        trackOrigins = true;
    if (auto store = assignmentAt(s)) {
      auto *lhs = store.lhs->IgnoreParenImpCasts();
      hasWrites = true;
      writes.insert(lhs);
      if (store.kind == BO_Assign)
        plainAssignLhs.insert(lhs);
    }
    if (auto *op = dyn_cast<BinaryOperator>(s)) {
      if (!op->isLogicalOp() && op->getOpcode() != BO_Comma &&
          !(ordered && (op->isAssignmentOp() || op->isShiftOp() || op->getOpcode() == BO_PtrMemD ||
                        op->getOpcode() == BO_PtrMemI)))
        arguments.push_back({op->getLHS(), op->getRHS()});
    }
    if (auto *init = dyn_cast<CXXConstructExpr>(s);
        init && init->getNumArgs() > 1 && !init->isListInitialization())
      arguments.emplace_back(init->arg_begin(), init->arg_end());
    auto *c = dyn_cast<CallExpr>(s);
    if (!c)
      return;
    // Since C++17 the postfix expression precedes all arguments, and
    // operator syntax follows the sequencing rules of the built-in operator.
    auto *op = dyn_cast<CXXOperatorCallExpr>(c);
    unsigned first = 0;
    if (ordered && op) {
      auto k = op->getOperator();
      if (k == OO_Call || k == OO_Subscript)
        first = 1;
      else if (op->isAssignmentOp() || k == OO_LessLess || k == OO_GreaterGreater || k == OO_ArrowStar ||
               k == OO_Comma || k == OO_AmpAmp || k == OO_PipePipe)
        first = c->getNumArgs();
    }
    bool callee =
        !ordered && !op && (variable(c->getCallee()) || !isa<DeclRefExpr>(strip(c->getCallee())));
    if (c->getNumArgs() + unsigned(callee) > first + 1) {
      arguments.emplace_back(c->arg_begin() + first, c->arg_end());
      if (callee)
        arguments.back().insert(arguments.back().begin(), c->getCallee());
    }
    auto *f = c->getDirectCallee();
    if (!f)
      return;
    auto q = name(f);
    if (addressOfCall(f) && c->getNumArgs() == 1)
      addressed.insert(strip(c->getArg(0)));
    if (check.unsafeCast(f))
      trackAddresses = trackStorage = trackOrigins = true;
    if (arrayOwner(c) || q == "lcpp::allocate" || q == "lcpp::deallocate" || q == "lcpp::construct_at" ||
        q == "lcpp::destroy_at" || q == "std::construct_at" || q == "std::destroy_at")
      trackStorage = trackOrigins = true;
    auto action = effect(c);
    if (action == Effect::InvalidateStorage || action == Effect::BorrowStorage ||
        action == Effect::BorrowBinding || action == Effect::Exchange)
      trackOrigins = true;
    if (action == Effect::InvalidateStorage || action == Effect::Exchange)
      hasWrites = true;
    if (action == Effect::Exchange) {
      auto a = variable(c->getArg(0)), b = variable(c->getArg(1));
      if (!isLocal(a) || !isLocal(b) || a->isInitCapture() || b->isInitCapture() ||
          a->getType()->isReferenceType() || b->getType()->isReferenceType() ||
          !check.ctx.hasSameType(a->getType(), b->getType()) ||
          !check.ctx.hasSameType(a->getType(), c->getArg(0)->getType()))
        check.report(c->getExprLoc(), "LCPP008", "exchange requires two whole local bindings");
      else
        swaps[c] = {a, b};
    }
    if (action == Effect::Consume)
      consume(c, c->getNumArgs() ? c->getArg(0) : receiver(c));
  }

  // A CFG chooses one order even when C++ permits either. Summarize only
  // reachable operations, using the alias facts at each operation's CFG site.
  void recordAccess(const Stmt *s, const State &state) {
    auto add = [&](Binding v, AccessKind kind, SourceLocation loc) {
      if (v)
        accesses[s].push_back({v, kind, loc});
    };
    auto target = [&](const Expr *e, AccessKind kind, SourceLocation loc) {
      e = strip(e);
      if (auto v = variable(e)) {
        add(v, kind, loc);
        return;
      }
      const FieldDecl *field = nullptr;
      const Expr *pointer = nullptr;
      if (auto *m = dyn_cast<MemberExpr>(e)) {
        if (variable(m->getBase()))
          field = dyn_cast<FieldDecl>(m->getMemberDecl());
        if (m->isArrow())
          pointer = m->getBase();
      } else if (auto *u = dyn_cast<UnaryOperator>(e); u && u->getOpcode() == UO_Deref)
        pointer = u->getSubExpr();
      else if (auto *sub = dyn_cast<ArraySubscriptExpr>(e))
        pointer = sub->getBase();

      // Even with an unknown pointee, two accesses through the same
      // parameter can conflict. Keep the pointer slot itself distinct.
      if (auto p = variable(pointer); p && p->getType()->isPointerType())
        accesses[s].push_back({p, kind, loc, field, true});
      for (auto o : addressOrigins(e, state.origins))
        accesses[s].push_back({o.root, kind, loc, field});
    };
    if (auto *r = dyn_cast<DeclRefExpr>(s)) {
      auto v = variable(r);
      if (!plainAssignLhs.count(r)) {
        if (!fieldBases.count(r))
          add(v, Read, r->getLocation());
        if (auto it = state.origins.find(v); it != state.origins.end())
          for (auto o : it->second)
            add(o.root, Dependency, r->getLocation());
      }
    } else if (auto *u = dyn_cast<UnaryOperator>(s)) {
      if (u->isIncrementDecrementOp())
        target(u->getSubExpr(), Write, u->getOperatorLoc());
      else if (u->getOpcode() == UO_Deref)
        target(u, Read, u->getOperatorLoc());
    } else if (auto store = assignmentAt(s)) {
      target(store.lhs, Write, store.loc);
    } else if (auto *sub = dyn_cast<ArraySubscriptExpr>(s)) {
      target(sub, Read, sub->getExprLoc());
    } else if (auto *m = dyn_cast<MemberExpr>(s)) {
      if (m->isArrow() || isa<FieldDecl>(m->getMemberDecl()))
        target(m, Read, m->getExprLoc());
    } else if (auto *c = dyn_cast<CallExpr>(s)) {
      auto loc = c->getExprLoc();
      if (auto it = consumes.find(c); it != consumes.end())
        add(it->second, Consume, loc);
      if (auto it = swaps.find(c); it != swaps.end()) {
        add(it->second.first, Exchange, loc);
        add(it->second.second, Exchange, loc);
      }
      if (effect(c) == Effect::InvalidateStorage && receiver(c))
        for (auto o : storageOrigins(c, state.origins))
          add(o.root, Invalidate, loc);
    }
  }

  using Summary = std::map<Binding, std::vector<Access>>;
  void collect(const Stmt *s, Summary &out) {
    if (!s)
      return;
    if (auto it = accesses.find(s); it != accesses.end())
      for (auto a : it->second)
        out[a.root].push_back(a);
    for (auto *sub : s->children())
      collect(sub, out);
  }
  static bool overlaps(const Access &a, const Access &b) {
    if (a.indirect != b.indirect)
      return false;
    if (a.field && b.field && a.field != b.field && a.field->getParent() == b.field->getParent() &&
        !a.field->getParent()->isUnion() && !a.field->isBitField() && !b.field->isBitField())
      return false;
    // A copied pointer depends on live storage without reading its pointee.
    auto strongest = std::max(a.kind, b.kind);
    return strongest >= Write && (std::min(a.kind, b.kind) != Dependency || strongest >= Exchange);
  }
  void conflicts() {
    static const char *labels[] = {"borrow",   "read",           "write",
                                   "exchange", "storage change", "consumption"};
    for (auto &args : arguments) {
      Summary previous;
      for (auto *arg : args) {
        Summary current;
        collect(arg, current);
        for (auto &[v, sites] : current) {
          auto &prior = previous[v];
          // Prefer the modification site over the read implicit in ++ or +=.
          const Access *left = nullptr, *right = nullptr;
          for (auto &a : sites)
            for (auto &b : prior)
              if (overlaps(a, b) && (!left || a.kind + b.kind > left->kind + right->kind)) {
                left = &b;
                right = &a;
              }
          if (left) {
            auto object = (right->indirect ? "*" : "") + v->getNameAsString();
            if (right->field)
              object += "." + right->field->getNameAsString();
            if (check.report(right->loc, "LCPP105",
                             std::string(labels[right->kind]) + " of '" + object + "' conflicts with " +
                                 labels[left->kind] +
                                 " in another operand with unspecified evaluation order"))
              check.note(left->loc, std::string("conflicting ") + labels[left->kind] + " here");
          }
          prior.insert(prior.end(), sites.begin(), sites.end());
        }
      }
    }
  }

  void checkScopeStore(SourceLocation loc, Binding dst, const Origins &os) {
    unsigned dstDepth = depths.count(dst) ? depths.at(dst) : 0;
    Origins escaping;
    for (auto u : os)
      if (depths.count(u.root) && depths.at(u.root) > dstDepth)
        escaping.insert(u);
    if (!escaping.empty())
      reportEscape(loc, escaping, "escapes inner scope into '" + dst->getNameAsString() + "'");
  }

  void checkAlias(SourceLocation loc, Binding alias, const Origins &os, const State &state,
                  bool atExit = false) {
    Binding source = nullptr;
    const CallExpr *exchange = nullptr;
    bool maybe = false;
    for (auto origin : os) {
      if (atExit && origin.cancelled)
        continue;
      auto v = origin.root;
      if (origin.change) {
        std::string label = alias ? "'" + alias->getNameAsString() + "'" : "an indirect pointer";
        if (check.report(loc, "LCPP109",
                         "cannot use " + label + " after a possible storage change to '" +
                             v->getNameAsString() + "'")) {
          if (atExit)
            check.note(alias->getLocation(), "deferred callback runs at scope exit. Cancel it before "
                                             "changing storage or capture an independent value.");
          check.note(origin.borrow->getExprLoc(),
                     "storage borrowed here through " + name(origin.borrow->getDirectCallee()),
                     origin.borrow->getSourceRange());
          check.note(origin.change->getExprLoc(),
                     name(origin.change->getDirectCallee()) + " may invalidate this borrow",
                     origin.change->getSourceRange());
          check.note(loc,
                     "Check that the element still exists and acquire a fresh borrow after the change.");
        }
        return;
      }
      auto it = state.consumed.find(v);
      if (it == state.consumed.end()) {
        maybe |= !alias || alias->getType()->isPointerType();
        continue;
      }
      maybe |= it->second.maybe;
      if (!source) {
        source = v;
        exchange = origin.exchange;
      }
    }
    if (!source)
      return;
    std::string what = alias ? "alias '" + alias->getNameAsString() + "'" : "indirect pointer";
    std::string why = maybe ? "possibly invalidated " : "use of ";
    if (check.report(loc, maybe ? "LCPP102" : "LCPP101",
                     why + what + " derived from consumed binding '" + source->getNameAsString() +
                         "'")) {
      if (atExit)
        check.note(alias->getLocation(), "deferred callback runs at scope exit. Cancel it before "
                                         "transfer or capture an independent value.");
      else if (alias)
        check.note(alias->getLocation(), "alias declared here");
      if (exchange)
        check.note(exchange->getExprLoc(), "lcpp::swap transferred this dependency here",
                   exchange->getSourceRange());
      check.note(state.consumed.at(source).origin, "binding consumed here");
    }
  }

  static void invalidate(State &state, Binding owner, const CallExpr *change) {
    for (auto &[v, os] : state.origins) {
      Origins changed;
      for (auto it = os.begin(); it != os.end();) {
        if (it->root == owner && it->borrow && !it->change) {
          auto invalid = *it;
          invalid.change = change;
          changed.insert(invalid);
          it = os.erase(it);
        } else
          ++it;
      }
      os.insert(changed.begin(), changed.end());
    }
  }

  void applyCall(const CallExpr *c, State &state, bool diagnose) {
    if (auto *mc = dyn_cast<CXXMemberCallExpr>(c)) {
      auto *method = mc->getMethodDecl();
      if (method && method->getIdentifier() && method->getName() == "cancel") {
        auto v = variable(mc->getImplicitObjectArgument());
        if (v && check.deferGuard(v->getType())) {
          state.cleanups.erase(v);
          Origins cancelled;
          for (auto o : state.origins[v]) {
            o.cancelled = true;
            cancelled.insert(o);
          }
          state.origins[v] = std::move(cancelled);
        }
      }
    }
    if (auto it = swaps.find(c); it != swaps.end()) {
      auto [a, b] = it->second;
      if (a == b)
        return;
      invalidate(state, a, c);
      invalidate(state, b, c);
      // Keep the last exchange as evidence, including across loop backedges.
      std::swap(state.origins[a], state.origins[b]);
      if (trackStorage) {
        std::swap(state.bases[a], state.bases[b]);
        if (state.cleanups.count(a) || state.cleanups.count(b))
          std::swap(state.cleanups[a], state.cleanups[b]);
      }
      if (trackViews)
        std::swap(state.views[a], state.views[b]);
      for (auto dst : {a, b}) {
        Origins moved;
        for (auto origin : state.origins[dst]) {
          origin.exchange = c;
          moved.insert(origin);
        }
        state.origins[dst] = std::move(moved);
      }
      auto left = state.exactTargets[a], right = state.exactTargets[b];
      state.exactTargets.erase(a);
      state.exactTargets.erase(b);
      if (left)
        state.exactTargets[b] = left;
      if (right)
        state.exactTargets[a] = right;
      if (diagnose) {
        checkScopeStore(c->getExprLoc(), a, state.origins[a]);
        checkScopeStore(c->getExprLoc(), b, state.origins[b]);
      }
      return;
    }
    auto action = effect(c);
    if (action == Effect::InvalidateStorage && receiver(c)) {
      auto *obj = receiver(c);
      if (obj->getType()->isPointerType()) {
        auto os = exprOrigins(obj, state.origins);
        for (auto o : os)
          invalidate(state, o.root, c);
      } else if (auto v = directBaseLocal(obj, true))
        invalidate(state, v, c);
      else if (auto *u = dyn_cast<UnaryOperator>(strip(obj)); u && u->getOpcode() == UO_Deref)
        for (auto o : exprOrigins(u->getSubExpr(), state.origins))
          invalidate(state, o.root, c);
    }
    if (diagnose && check.scope.audit && check.unsafeCast(c->getDirectCallee())) {
      auto *src = c->getArg(0);
      auto &d = check.ctx.getDiagnostics();
      d.Report(c->getExprLoc(),
               d.getCustomDiagID(DiagnosticsEngine::Remark, "[LCPP-AUDIT] reinterpret %0 as %1"))
          << src->getType() << c->getType();
      for (auto o : exprOrigins(src, state.origins))
        check.note(o.borrow ? o.borrow->getExprLoc() : o.root->getLocation(),
                   "cast depends on '" + o.root->getNameAsString() + "' here");
      for (auto &[site, offset] : slot(src, state))
        check.note(site->getExprLoc(), "storage acquired here, byte offset " +
                                           (offset ? std::to_string(*offset) : std::string("unknown")));
    }
    if (diagnose && check.scope.audit && action == Effect::Unknown &&
        (!c->getDirectCallee() || !check.business(c->getDirectCallee()->getLocation()))) {
      for (auto *arg : c->arguments())
        if (!exprOrigins(arg, state.origins).empty()) {
          auto &d = check.ctx.getDiagnostics();
          d.Report(c->getExprLoc(),
                   d.getCustomDiagID(DiagnosticsEngine::Remark,
                                     "[LCPP-AUDIT] external call receives a local borrow. Verify that "
                                     "it does not retain the address."));
          break;
        }
    }
  }

  View viewOf(const Expr *e, const State &state) const {
    if (!e || !e->getType()->isPointerType())
      return {};
    e = e->IgnoreParens();
    if (auto *cast = dyn_cast<CastExpr>(e)) {
      if (cast->getCastKind() == CK_ArrayToPointerDecay)
        return {cast, nullptr};
      auto src = viewOf(cast->getSubExpr(), state);
      if (isBasePointerCast(cast) && !src.range)
        src.base = cast;
      return src;
    }
    if (auto *clean = dyn_cast<ExprWithCleanups>(e))
      return viewOf(clean->getSubExpr(), state);
    if (auto *alloc = dyn_cast<CXXNewExpr>(e); alloc && alloc->isArray())
      return {alloc, nullptr};
    if (auto *c = dyn_cast<CallExpr>(e)) {
      auto *f = c->getDirectCallee();
      if (effect(c) == Effect::BorrowStorage && f->getNameAsString() == "data")
        return {c, nullptr};
      if (c->getNumArgs() && (check.primitive(f) || effect(c) == Effect::PreserveOrigin))
        return viewOf(c->getArg(0), state);
    }
    if (auto *cond = dyn_cast<ConditionalOperator>(e)) {
      auto v = viewOf(cond->getTrueExpr(), state);
      v.join(viewOf(cond->getFalseExpr(), state));
      return v;
    }
    if (auto *op = dyn_cast<BinaryOperator>(e)) {
      if (op->isAdditiveOp())
        return viewOf(op->getLHS()->getType()->isPointerType() ? op->getLHS() : op->getRHS(), state);
      if (op->getOpcode() == BO_Comma || op->getOpcode() == BO_Assign)
        return viewOf(op->getRHS(), state);
    }
    if (auto *u = dyn_cast<UnaryOperator>(e); u && u->isIncrementDecrementOp())
      return viewOf(u->getSubExpr(), state);
    if (auto v = variable(e)) {
      if (auto it = state.views.find(v); it != state.views.end())
        return it->second;
      if (auto *p = dyn_cast<ParmVarDecl>(v); p && p->getOriginalType()->isArrayType())
        return {e, nullptr};
    }
    return {};
  }

  void checkView(const Stmt *s, const State &state) const {
    auto step = [&](const Expr *p, SourceLocation loc) {
      auto v = viewOf(p, state);
      if (v.base &&
          check.report(loc, "LCPP012",
                       "pointer arithmetic on a base subobject cannot traverse derived elements"))
        check.note(v.base->getExprLoc(),
                   "pointer converted to " + v.base->getType().getAsString() + " here");
    };
    if (auto *cast = dyn_cast<CastExpr>(s); cast && isBasePointerCast(cast)) {
      if (auto *range = viewOf(cast->getSubExpr(), state).range)
        if (check.report(cast->getExprLoc(), "LCPP012",
                         "derived array storage cannot be viewed as an array through " +
                             cast->getType().getAsString()))
          check.note(range->getExprLoc(), "derived element range originates here");
    } else if (auto *sub = dyn_cast<ArraySubscriptExpr>(s))
      step(sub->getBase(), sub->getExprLoc());
    else if (auto *op = dyn_cast<UnaryOperator>(s); op && op->isIncrementDecrementOp())
      step(op->getSubExpr(), op->getOperatorLoc());
    else if (auto *op = dyn_cast<BinaryOperator>(s);
             op && (op->isAdditiveOp() || op->getOpcode() == BO_AddAssign ||
                    op->getOpcode() == BO_SubAssign)) {
      step(op->getLHS(), op->getOperatorLoc());
      step(op->getRHS(), op->getOperatorLoc());
    } else {
      const Expr *value = nullptr;
      if (auto *init = dyn_cast<CXXConstructExpr>(s);
          init && init->getConstructionKind() == CXXConstructionKind::Complete &&
          init->getConstructor()->isCopyOrMoveConstructor())
        value = init->getArg(0);
      else if (auto store = assignmentAt(s); store && isa<CallExpr>(s))
        value = store.rhs;
      else if (auto *call = dyn_cast<CXXMemberCallExpr>(s))
        value = insertedValue(call);
      if (!value)
        return;
      auto *u = dyn_cast<UnaryOperator>(strip(value));
      if (u && u->getOpcode() == UO_Deref)
        if (auto *base = viewOf(u->getSubExpr(), state).base)
          if (check.report(value->getExprLoc(), "LCPP011",
                           "copying a base subobject by value slices the derived object"))
            check.note(base->getExprLoc(), "base pointer formed here");
    }
  }

  Offset constant(const Expr *e) const {
    if (!e || e->isValueDependent() || !e->getType()->isIntegralOrEnumerationType())
      return {};
    auto n = e->getIntegerConstantExpr(check.ctx);
    if (!n || !n->isSignedIntN(64) || (n->isUnsigned() && n->getActiveBits() > 63))
      return {};
    return n->getSExtValue();
  }

  int64_t stride(QualType type) const {
    if (type->isPointerType())
      type = type->getPointeeType();
    else if (auto *spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl());
             spec && standardType(spec) == "unique_ptr")
      type = check.ctx.getBaseElementType(spec->getTemplateArgs()[0].getAsType());
    else if (type->isIntegerType())
      return 1; // address arithmetic on uintptr_t
    if (type->isIncompleteType() || type->isDependentType() || !type->isObjectType() ||
        type->isVariablyModifiedType())
      return 1;
    return std::max<int64_t>(1, check.ctx.getTypeSizeInChars(type).getQuantity());
  }

  Positions shifted(Positions pos, QualType pointer, Offset delta, bool subtract = false) const {
    if (pos.empty())
      return pos;
    int64_t bytes;
    if (delta && !__builtin_mul_overflow(*delta, stride(pointer), &bytes))
      delta = bytes;
    else
      delta.reset();
    for (auto &[site, offset] : pos) {
      int64_t result;
      if (!offset || !delta ||
          (subtract ? __builtin_sub_overflow(*offset, *delta, &result)
                    : __builtin_add_overflow(*offset, *delta, &result)))
        offset.reset();
      else
        offset = result;
    }
    return pos;
  }

  static bool arrayOwner(const CallExpr *c) {
    auto *m = dyn_cast_or_null<CXXMethodDecl>(c->getDirectCallee());
    if (!m || standardType(m->getParent()) != "unique_ptr")
      return false;
    auto *spec = cast<ClassTemplateSpecializationDecl>(m->getParent());
    return spec->getTemplateArgs()[0].getAsType()->isArrayType();
  }

  Positions slot(const Expr *e, const State &state) const {
    e = strip(e);
    if (!e)
      return {};
    if (auto v = variable(e)) {
      auto it = state.bases.find(v);
      return it == state.bases.end() ? Positions{} : it->second;
    }
    if (state.phases.count(e))
      return {{e, 0}};
    if (auto *n = dyn_cast<CXXNewExpr>(e); n && n->getNumPlacementArgs() == 1)
      return slot(n->getPlacementArg(0), state);
    if (auto *b = dyn_cast<BinaryOperator>(e)) {
      if (b->getOpcode() == BO_Comma)
        return slot(b->getRHS(), state);
      if (trackAddresses && b->isAdditiveOp() && b->getType()->isIntegerType() &&
          b->getLHS()->getType()->isIntegerType() && b->getRHS()->getType()->isIntegerType()) {
        auto pos = shifted(slot(b->getLHS(), state), b->getType(), constant(b->getRHS()),
                           b->getOpcode() == BO_Sub);
        if (b->getOpcode() == BO_Add)
          joinPositions(pos, shifted(slot(b->getRHS(), state), b->getType(), constant(b->getLHS())));
        return pos;
      }
      if (b->isAdditiveOp() && b->getType()->isPointerType()) {
        auto *p = b->getLHS(), *i = b->getRHS();
        if (!p->getType()->isPointerType())
          std::swap(p, i);
        return shifted(slot(p, state), p->getType(), constant(i), b->getOpcode() == BO_Sub);
      }
    }
    if (auto *co = dyn_cast<ConditionalOperator>(e)) {
      auto out = slot(co->getTrueExpr(), state);
      joinPositions(out, slot(co->getFalseExpr(), state));
      return out;
    }
    const Expr *arg = nullptr;
    if (auto *u = dyn_cast<UnaryOperator>(e); u && u->getOpcode() == UO_AddrOf)
      arg = strip(u->getSubExpr());
    if (auto *c = dyn_cast<CallExpr>(e); c && addressOfCall(c->getDirectCallee()) && c->getNumArgs())
      arg = strip(c->getArg(0));
    if (arg) {
      if (auto *sub = dyn_cast<ArraySubscriptExpr>(arg))
        return shifted(slot(sub->getBase(), state), sub->getBase()->getType(), constant(sub->getIdx()));
      if (auto *deref = dyn_cast<UnaryOperator>(arg); deref && deref->getOpcode() == UO_Deref)
        return slot(deref->getSubExpr(), state);
      if (auto *op = dyn_cast<CXXOperatorCallExpr>(arg);
          op && op->getOperator() == OO_Subscript && arrayOwner(op))
        return shifted(slot(op->getArg(0), state), op->getArg(0)->getType(), constant(op->getArg(1)));
    }
    if (auto *call = dyn_cast<CallExpr>(e)) {
      auto *f = call->getDirectCallee();
      if (arrayOwner(call) && f->getNameAsString() == "get")
        return slot(receiver(call), state);
      if (call->getNumArgs() && (name(f) == "lcpp::construct_at" || name(f) == "std::construct_at" ||
                                 check.primitive(f) || check.unsafeCast(f)))
        return slot(call->getArg(0), state);
    }
    return {};
  }

  enum class StorageOp { Access, Construct, Destroy, Release, Delete, DeleteArray };
  void applyStorage(StorageOp op, const Positions &pos, SourceLocation loc, State &state, bool diagnose,
                    Offset count = {}) {
    for (auto [site, offset] : pos) {
      auto &block = state.phases.at(site);
      auto error = [&, source = site](llvm::StringRef msg) {
        if (diagnose && check.report(loc, "LCPP015", msg.str()))
          check.note(source->getExprLoc(), "storage acquired here");
      };
      if (block.released) {
        error("storage may already have been released");
        continue;
      }
      if (op == StorageOp::Release || op == StorageOp::Delete || op == StorageOp::DeleteArray) {
        auto *n = dyn_cast<CXXNewExpr>(site);
        auto *call = dyn_cast<CallExpr>(site);
        bool array = (n && n->isArray()) || (call && arrayOwner(call));
        if (offset && *offset != 0)
          error("release requires the original base, not an interior pointer");
        else if ((op == StorageOp::Release) != (!n && !array) ||
                 (op != StorageOp::Release && (op == StorageOp::DeleteArray) != array))
          error("release must match the original allocation operation");
        else if (count && block.count && count != block.count)
          error("deallocate count differs from allocation count");
        else if (op == StorageOp::Release && block.contains(Live))
          error("deallocate requires clean storage but an element may still be live");
        else if (op != StorageOp::Release && block.contains(Raw))
          error("delete requires live objects in every slot");
        block.released = true;
        continue;
      }
      if (!offset) {
        // Unknown element writes can change any slot. Keep identity, extent
        // and release state, but do not invent a definite element phase.
        if (op != StorageOp::Access) {
          block.initial = Unknown;
          block.elements.clear();
        }
        continue;
      }
      // The element state belongs to the allocation's original element type.
      auto *source = dyn_cast<CallExpr>(site);
      auto width = stride(source && arrayOwner(source) ? receiver(source)->getType() : site->getType());
      if (*offset < 0 || (block.count && *offset / width >= *block.count)) {
        error("element offset is outside the allocated range");
        continue;
      }
      *offset /= width;
      auto phase = block.at(*offset);
      if (op == StorageOp::Construct && (phase & Live))
        error("construction may overwrite a live object");
      if (op != StorageOp::Construct && (phase & Raw))
        error("operation requires a live element");
      if (op != StorageOp::Access)
        block.elements[*offset] =
            (op == StorageOp::Construct ? Live : Raw) | (pos.size() > 1 ? phase : Unknown);
    }
  }

  void storageStep(const Stmt *s, State &state, bool diagnose) {
    const Expr *p = nullptr;
    Offset count;
    auto op = StorageOp::Access;
    if (auto *n = dyn_cast<CXXNewExpr>(s)) {
      if (!n->getNumPlacementArgs()) {
        state.phases[n] = {Live,
                           n->isArray() ? constant(n->getArraySize().value_or(nullptr)) : Offset(1)};
        return;
      }
      if (!n->getOperatorNew() || !n->getOperatorNew()->isReservedGlobalPlacementOperator())
        return;
      p = n->getPlacementArg(0);
      op = StorageOp::Construct;
    } else if (auto *c = dyn_cast<CallExpr>(s)) {
      auto *f = c->getDirectCallee();
      auto q = name(f);
      if (arrayOwner(c)) {
        auto v = variable(receiver(c));
        if (!v)
          return;
        auto method = f->getNameAsString();
        if (method == "reset" || method == "release") {
          if (diagnose && method == "reset")
            checkArrayOwner(v, state, c->getExprLoc());
          if (method == "release") {
            BlockState released{Live, {}};
            if (state.bases[v].size() == 1)
              released = state.phases.at(state.bases[v].begin()->first);
            state.phases[c] = std::move(released);
            state.bases.erase(v);
          } else {
            state.bases[v] = c->getNumArgs() ? slot(c->getArg(0), state) : Positions{};
          }
        } else if (method == "get" || method == "operator[]") {
          if (state.bases[v].empty()) {
            state.phases[c] = {Live, {}};
            state.bases[v] = {{c, 0}};
          }
          if (method == "operator[]" && c->getNumArgs() == 2 && !addressed.count(c))
            applyStorage(op, shifted(state.bases[v], v->getType(), constant(c->getArg(1))),
                         c->getExprLoc(), state, diagnose);
        }
        return;
      }
      if (q == "lcpp::allocate" && c->getNumArgs() == 2) {
        state.phases[c] = {Raw, constant(c->getArg(1))};
        return;
      }
      unsigned i = 0;
      if (q == "lcpp::construct_at" || q == "std::construct_at")
        op = StorageOp::Construct;
      else if (q == "lcpp::destroy_at" || q == "std::destroy_at")
        op = StorageOp::Destroy;
      else if (q == "lcpp::deallocate") {
        op = StorageOp::Release;
        i = 1;
      } else if (auto *m = dyn_cast_or_null<CXXMethodDecl>(f); m && m->getIdentifier() &&
                                                               m->getName() == "deallocate" &&
                                                               !standardType(m->getParent()).empty()) {
        op = StorageOp::Release;
        i = standardType(m->getParent()) == "allocator_traits" ? 1 : 0;
      } else
        return;
      if (i >= c->getNumArgs())
        return;
      p = c->getArg(i);
      if (op == StorageOp::Release && c->getNumArgs() > i + 1)
        count = constant(c->getArg(i + 1));
    } else if (auto *del = dyn_cast<CXXDeleteExpr>(s)) {
      op = del->isArrayForm() ? StorageOp::DeleteArray : StorageOp::Delete;
      p = del->getArgument();
    } else if (auto *sub = dyn_cast<ArraySubscriptExpr>(s); sub && !addressed.count(s)) {
      applyStorage(
          op, shifted(slot(sub->getBase(), state), sub->getBase()->getType(), constant(sub->getIdx())),
          sub->getExprLoc(), state, diagnose);
      return;
    } else if (auto *u = dyn_cast<UnaryOperator>(s); u && u->isIncrementDecrementOp()) {
      if (auto v = variable(u->getSubExpr()); v && state.bases.count(v))
        state.bases[v] = shifted(state.bases[v], v->getType(), 1, u->isDecrementOp());
      return;
    } else if (auto *u = dyn_cast<UnaryOperator>(s);
               u && u->getOpcode() == UO_Deref && !addressed.count(s))
      p = u->getSubExpr();
    else if (auto *m = dyn_cast<MemberExpr>(s); m && m->isArrow())
      p = m->getBase();
    else
      return;

    if (diagnose && op != StorageOp::Access) {
      for (auto o : exprOrigins(p, state.origins)) {
        bool element =
            (op == StorageOp::Construct || op == StorageOp::Destroy) && o.borrow && arrayOwner(o.borrow);
        if (o.leased || (!element && (o.borrow || (op != StorageOp::Construct && isLocal(o.root)) ||
                                      (op == StorageOp::Release && protectedStorage(o.root))))) {
          check.report(s->getBeginLoc(), "LCPP015", "cannot manage lifetime through a borrowed address");
          return;
        }
      }
    }
    applyStorage(op, slot(p, state), s->getBeginLoc(), state, diagnose, count);
  }

  // Snapshot pointer values at registration. The pointed-to storage is
  // checked in the state at destruction, in the CFG's actual cleanup order.
  void registerCleanup(Binding v, const Expr *init, State &state) {
    state.cleanups.erase(v);
    if (!init)
      return;
    auto *call = dyn_cast<CallExpr>(init->IgnoreUnlessSpelledInSource());
    if (!call || !call->getNumArgs())
      return;
    if (check.primitive(call->getDirectCallee())) {
      if (auto source = variable(call->getArg(0))) {
        state.cleanups[v] = state.cleanups[source];
        state.cleanups.erase(source);
      }
      return;
    }
    if (name(call->getDirectCallee()) != "lcpp::defer")
      return;
    auto *lambda = dyn_cast<LambdaExpr>(call->getArg(0)->IgnoreUnlessSpelledInSource());
    if (!lambda)
      return;
    auto &action = state.cleanups[v];
    action.body = lambda;
    auto it = lambda->capture_init_begin();
    for (auto &cap : lambda->captures()) {
      auto *init = *it++;
      if (cap.capturesVariable() && init &&
          (init->getType()->isPointerType() || (trackAddresses && init->getType()->isIntegerType())))
        if (auto *binding = dyn_cast<VarDecl>(cap.getCapturedVar()))
          action.captures[binding] = slot(init, state);
    }
  }

  // Model straight-line cleanup only. Do not replay mutually exclusive
  // branches or pretend to know the effects of opaque callbacks.
  void runCleanup(Binding v, State &state, bool diagnose) {
    auto it = state.cleanups.find(v);
    if (it == state.cleanups.end())
      return;
    auto action = std::move(it->second);
    state.cleanups.erase(it);
    if (!action.body || action.captures.empty())
      return;
    State local;
    local.phases = state.phases;
    local.bases = std::move(action.captures);
    auto *body = dyn_cast<CompoundStmt>(action.body->getBody());
    if (!body)
      return;
    for (auto *stmt : body->body()) {
      if (!isa<Expr>(stmt))
        break;
      auto visit = [&](auto &self, const Stmt *node) -> void {
        if (!node ||
            isa<LambdaExpr, UnaryExprOrTypeTraitExpr, CXXNoexceptExpr, AbstractConditionalOperator>(
                node))
          return;
        if (auto *op = dyn_cast<BinaryOperator>(node); op && op->isLogicalOp())
          return;
        for (auto *sub : node->children())
          self(self, sub);
        storageStep(node, local, diagnose);
      };
      visit(visit, stmt);
    }
    for (auto &[site, block] : state.phases) {
      if (action.maybe)
        block.join(local.phases.at(site));
      else
        block = local.phases.at(site);
    }
  }

  void checkArrayOwner(Binding v, const State &state, SourceLocation loc) {
    auto it = state.bases.find(v);
    if (it == state.bases.end() || standardType(v->getType()->getAsCXXRecordDecl()) != "unique_ptr")
      return;
    auto *spec = cast<ClassTemplateSpecializationDecl>(v->getType()->getAsCXXRecordDecl());
    if (standardType(spec->getTemplateArgs()[1].getAsType()->getAsCXXRecordDecl()) != "default_delete")
      return;
    for (auto [site, offset] : it->second)
      if (state.phases.at(site).contains(Raw))
        if (check.report(loc, "LCPP015", "array owner may delete an element whose lifetime has ended"))
          check.note(v->getLocation(), "reconstruct the element before the owner destroys the array");
  }

  State transfer(const CFGBlock *block, State state, bool diagnose) {
    for (auto element : *block) {
      if (trackStorage) {
        if (auto dtor = element.getAs<CFGAutomaticObjDtor>()) {
          auto v = dtor->getVarDecl();
          runCleanup(v, state, diagnose);
          if (diagnose && !state.consumed.count(v))
            checkArrayOwner(v, state, v->getLocation());
        }
      }
      // Scope exit implicitly uses every dependency of a still-active callback.
      if (diagnose && trackOrigins) {
        if (auto dtor = element.getAs<CFGAutomaticObjDtor>()) {
          auto v = dtor->getVarDecl();
          auto os = state.origins.find(v);
          auto consumed = state.consumed.find(v);
          if (os != state.origins.end() && check.deferGuard(v->getType()) &&
              (consumed == state.consumed.end() || consumed->second.maybe)) {
            auto *exit = dtor->getTriggerStmt();
            checkAlias(exit ? exit->getEndLoc() : v->getLocation(), v, os->second, state, true);
          }
        }
      }
      auto stmt = element.getAs<CFGStmt>();
      if (!stmt)
        continue;
      auto *s = stmt->getStmt();
      if (diagnose)
        if (auto *p = adoptedPointer(s))
          checkAdoption(p, state);
      if (trackStorage)
        storageStep(s, state, diagnose);
      if (diagnose && !arguments.empty() && (hasWrites || !consumes.empty()))
        recordAccess(s, state);
      if (diagnose && trackViews)
        checkView(s, state);
      if (auto *decl = dyn_cast<DeclStmt>(s)) {
        for (auto *d : decl->decls())
          if (auto *v = dyn_cast<VarDecl>(d)) {
            state.consumed.erase(v);
            if (trackStorage && check.deferGuard(v->getType()))
              registerCleanup(v, v->getInit(), state);
            if (trackStorage && v->hasInit() &&
                standardType(v->getType()->getAsCXXRecordDecl()) == "unique_ptr") {
              auto *init = v->getInit()->IgnoreUnlessSpelledInSource();
              if (auto *c = dyn_cast<CallExpr>(init);
                  c && c->getNumArgs() && name(c->getDirectCallee()) == "std::make_unique" &&
                  cast<ClassTemplateSpecializationDecl>(v->getType()->getAsCXXRecordDecl())
                      ->getTemplateArgs()[0]
                      .getAsType()
                      ->isArrayType()) {
                state.phases[c] = {Live, constant(c->getArg(0))};
                state.bases[v] = {{c, 0}};
              } else if (auto pos = slot(init, state); !pos.empty())
                state.bases[v] = std::move(pos);
            }
            if (trackStorage &&
                (v->getType()->isPointerType() || (trackAddresses && v->getType()->isIntegerType()))) {
              state.bases.erase(v);
              if (auto site = slot(v->getInit(), state); !site.empty())
                state.bases[v] = site;
            }
            if (trackViews && v->getType()->isPointerType())
              state.views[v] = viewOf(v->getInit(), state);
            state.origins.erase(v);
            state.exactTargets.erase(v);
            if (trackOrigins && v->hasInit() && v->hasGlobalStorage()) {
              if (diagnose)
                reportEscape(v->getLocation(), exprOrigins(v->getInit(), state.origins),
                             "escapes into static or thread-local storage");
            } else if (trackOrigins && isLocal(v) && v->hasInit()) {
              if (auto target = exactTarget(v->getInit(), state))
                state.exactTargets[v] = target;
              auto os = exprOrigins(v->getInit(), state.origins);
              if (!os.empty()) {
                if (diagnose)
                  checkScopeStore(v->getLocation(), v, os);
                state.origins[v] = std::move(os);
              }
            }
          }
      }
      if (diagnose && trackOrigins) {
        // In **q the intermediate pointer is loaded without a named binding.
        auto *cast = dyn_cast<ImplicitCastExpr>(s);
        if (cast && cast->getCastKind() == CK_LValueToRValue && cast->getType()->isPointerType() &&
            isa<UnaryOperator, ArraySubscriptExpr>(strip(cast->getSubExpr()))) {
          checkAlias(cast->getExprLoc(), nullptr, exprOrigins(cast, state.origins), state);
        }
      }
      // The target may have been evaluated before an argument consumed it.
      // Recheck at the write itself, including writes through a known alias.
      if (diagnose && !state.consumed.empty()) {
        if (auto store = assignmentAt(s)) {
          for (auto origin : addressOrigins(store.lhs, state.origins)) {
            auto it = state.consumed.find(origin.root);
            if (it == state.consumed.end())
              continue;
            if (check.report(strip(store.lhs)->getExprLoc(), "LCPP103",
                             "cannot write to " + std::string(it->second.maybe ? "possibly " : "") +
                                 "consumed binding '" + origin.root->getNameAsString() + "'"))
              check.note(it->second.origin, "binding consumed here");
          }
        }
      }
      if (diagnose) {
        if (auto *r = dyn_cast<DeclRefExpr>(s)) {
          auto v = variable(r);
          if (auto it = state.consumed.find(v); it != state.consumed.end()) {
            bool assignment = writes.count(r);
            const auto &fact = it->second;
            auto code = assignment ? "LCPP103" : fact.maybe ? "LCPP102" : "LCPP101";
            std::string why = assignment   ? "cannot assign to consumed binding "
                              : fact.maybe ? "possibly consumed binding "
                                           : "use of consumed binding ";
            if (check.report(r->getLocation(), code, why + "'" + v->getNameAsString() + "'"))
              check.note(fact.origin, "binding consumed here");
          } else if (trackOrigins && !plainAssignLhs.count(r)) {
            if (auto oit = state.origins.find(v); oit != state.origins.end()) {
              checkAlias(r->getLocation(), v, oit->second, state);
            }
          }
        }
      }
      if (trackOrigins) {
        if (auto *u = dyn_cast<UnaryOperator>(s); u && u->isIncrementDecrementOp())
          state.exactTargets.erase(variable(u->getSubExpr()));
        if (auto *ret = dyn_cast<ReturnStmt>(s); ret && ret->getRetValue()) {
          if (diagnose) {
            auto os = exprOrigins(ret->getRetValue(), state.origins);
            reportEscape(ret->getReturnLoc(), os, "escapes function via return");
          }
        } else if (auto *bo = dyn_cast<BinaryOperator>(s); bo && bo->isAssignmentOp()) {
          auto os = exprOrigins(bo->getRHS(), state.origins);
          auto *lhs = bo->getLHS();
          auto direct = variable(lhs);
          if (auto *u = dyn_cast<UnaryOperator>(strip(lhs)); u && u->getOpcode() == UO_Deref)
            direct = exactTarget(u->getSubExpr(), state);
          if (isLocal(direct)) {
            if (trackStorage && (direct->getType()->isPointerType() ||
                                 (trackAddresses && direct->getType()->isIntegerType()))) {
              auto site = slot(bo->getRHS(), state);
              if (bo->getOpcode() == BO_AddAssign || bo->getOpcode() == BO_SubAssign)
                state.bases[direct] = shifted(state.bases[direct], direct->getType(),
                                              constant(bo->getRHS()), bo->getOpcode() == BO_SubAssign);
              else if (!site.empty() && bo->getOpcode() == BO_Assign)
                state.bases[direct] = site;
              else
                state.bases.erase(direct);
            }
            if (trackViews && direct->getType()->isPointerType() && bo->getOpcode() == BO_Assign)
              state.views[direct] = viewOf(bo->getRHS(), state);
            auto target = exactTarget(bo->getRHS(), state);
            if (bo->getOpcode() == BO_Assign && target)
              state.exactTargets[direct] = target;
            else
              state.exactTargets.erase(direct);
            if (bo->getOpcode() == BO_Assign) {
              if (os.empty())
                state.origins.erase(direct);
              else {
                if (diagnose)
                  checkScopeStore(bo->getOperatorLoc(), direct, os);
                state.origins[direct] = std::move(os);
              }
            } else if (!os.empty()) {
              if (diagnose)
                checkScopeStore(bo->getOperatorLoc(), direct, os);
              state.origins[direct].insert(os.begin(), os.end());
            }
          } else if (!os.empty()) {
            if (auto base = directBaseLocal(lhs)) {
              if (diagnose)
                checkScopeStore(bo->getOperatorLoc(), base, os);
              state.origins[base].insert(os.begin(), os.end());
            } else if (diagnose) {
              reportEscape(bo->getOperatorLoc(), os, "escapes into non-local storage");
            }
          }
        } else if (auto *c = dyn_cast<CallExpr>(s)) {
          applyCall(c, state, diagnose);
          if (diagnose && effect(c) == Effect::Escape) {
            Origins os;
            for (auto *arg : c->arguments()) {
              auto sub = exprOrigins(arg, state.origins);
              os.insert(sub.begin(), sub.end());
            }
            reportEscape(c->getExprLoc(), os, "escapes across an asynchronous or escaping boundary",
                         true);
          }
          if (auto *mc = dyn_cast<CXXMemberCallExpr>(c); mc && isContainerMutator(mc)) {
            Origins os;
            unsigned start = 0;
            auto method = mc->getMethodDecl()->getName();
            if ((method == "insert" || method == "emplace") &&
                methodEffect(mc->getMethodDecl()) == Effect::InvalidateStorage)
              start = 1;
            for (unsigned i = start; i < mc->getNumArgs(); ++i) {
              auto sub = exprOrigins(mc->getArg(i), state.origins);
              os.insert(sub.begin(), sub.end());
            }
            if (!os.empty()) {
              if (auto dst = directBaseLocal(mc->getImplicitObjectArgument())) {
                if (diagnose)
                  checkScopeStore(mc->getExprLoc(), dst, os);
                state.origins[dst].insert(os.begin(), os.end());
              } else if (diagnose) {
                reportEscape(mc->getExprLoc(), os, "escapes into non-local container or slot");
              }
            }
          }
        }
      }
      if (auto it = consumes.find(s); it != consumes.end())
        state.consumed[it->second] = {s->getBeginLoc(), false};
    }
    return state;
  }

  void run() {
    CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    options.AddInitializers = true;
    options.AddImplicitDtors = true;
    auto cfg = CFG::buildCFG(fn, fn->getBody(), &check.ctx, options);
    if (!cfg) {
      check.report(fn->getLocation(), "LCPP106", "cannot build control-flow graph");
      return;
    }
    for (auto *p : fn->parameters())
      depths[p] = 0;
    collectDepths(fn->getBody(), 0);
    for (auto *block : *cfg) {
      if (isa_and_nonnull<CXXTryStmt>(block->getTerminatorStmt()))
        unsupported = true;
      for (auto e : *block)
        if (auto st = e.getAs<CFGStmt>())
          inspect(st->getStmt());
    }
    if (consumes.empty() && !trackOrigins && (!hasWrites || arguments.empty()))
      return;
    if (!consumes.empty() && (unsupported || isa<CoroutineBodyStmt>(fn->getBody()))) {
      check.report(fn->getLocation(), "LCPP106",
                   "consumption across exceptions or suspension is unsupported");
      return;
    }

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
    for (auto *block : *cfg)
      if (auto it = inputs.find(block); it != inputs.end())
        transfer(block, it->second, true);
    if (!accesses.empty())
      conflicts();
  }
};
} // namespace
void Check::flow(FunctionDecl *fn) { Analysis{*this, fn}.run(); }
} // namespace limited
