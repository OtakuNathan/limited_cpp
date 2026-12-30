#include "effects.hpp"
#include <clang/AST/EvaluatedExprVisitor.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendPluginRegistry.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringSet.h>

namespace limited {
static fs::path pathFor(SourceManager &sm, SourceLocation loc) {
  auto file = sm.getFileEntryRefForID(sm.getFileID(sm.getExpansionLoc(loc)));
  if (!file)
    return {};
  std::error_code ec;
  auto path = fs::weakly_canonical(fs::absolute(file->getName().str(), ec), ec);
  return ec ? fs::path{} : path;
}
static bool within(const fs::path &p, const std::vector<fs::path> &dirs) {
  for (auto &root : dirs)
    if (std::mismatch(root.begin(), root.end(), p.begin(), p.end()).first == root.end())
      return true;
  return false;
}
bool Check::business(SourceLocation loc) {
  if (loc.isInvalid())
    return false;
  auto &sm = ctx.getSourceManager();
  auto key = sm.getFileID(sm.getExpansionLoc(loc)).getHashValue();
  auto [it, fresh] = files.emplace(key, false);
  if (fresh) {
    auto p = pathFor(sm, loc);
    it->second = within(p, scope.roots) && !within(p, scope.trusted) &&
                 p != scope.sdk / "limited_cpp/move.hpp" && p != scope.sdk / "limited_cpp/swap.hpp" &&
                 p != scope.sdk / "limited_cpp/defer.hpp" &&
                 p != scope.sdk / "limited_cpp/storage.hpp" && p != scope.sdk / "limited_cpp/unsafe.hpp";
  }
  return it->second;
}
bool Check::report(SourceLocation loc, llvm::StringRef code, std::string message) {
  if (!seen.emplace(loc.getRawEncoding(), code.str()).second)
    return false;
  auto &d = ctx.getDiagnostics();
  d.Report(loc, d.getCustomDiagID(DiagnosticsEngine::Error, "[%0] %1")) << code << message;
  auto hint =
      llvm::StringSwitch<llvm::StringRef>(code)
          .Case("LCPP001", "Pass an independent value or a Lease with the required access.")
          .Case("LCPP002", "Use a single Owner and Lease handles for sharing, or FF for coordination.")
          .Case("LCPP003", "Capture an independent value or transfer a live Owner into the closure.")
          .Case("LCPP004",
                "Provide a genuine nonthrowing move or copy a copyable value before transfer.")
          .Case("LCPP005", "Keep permitted assignments in separate statements. Read the target "
                           "afterward, or initialize a new binding.")
          .Case("LCPP006", "Pass a value to keep it. Call lcpp::move directly only to give it up.")
          .Case("LCPP007", "Perform fallible preparation before transfer. Keep cleanup nonthrowing.")
          .Case("LCPP008",
                "Use lcpp::swap on two complete mutable local values of the same supported type.")
          .Case("LCPP009", "Declare the conversion explicit. Construct the target directly or request "
                           "the conversion at the call site.")
          .Case("LCPP011", "Keep the derived value intact, pass a pointer or Lease, or construct an "
                           "explicit projection from fields.")
          .Case("LCPP012", "Iterate with the derived element type. Convert one element at a time for "
                           "single-object access.")
          .Case("LCPP014", "Use an Owner or a storage module with the required permission. Keep "
                           "destroy_at and deallocate separate.")
          .Case("LCPP015", "Destroy live objects exactly once before returning storage. deallocate only "
                           "releases raw storage.")
          .Case("LCPP016", "A borrow cannot become an Owner. Move the existing unique_ptr with "
                           "lcpp::move or keep the borrow.")
          .Case("LCPP017", "Use lcpp::unsafe_reinterpret_cast directly in a module granted "
                           "UNSAFE_REINTERPRET. Keep the owner and the original allocation base.")
          .Case("LCPP019", "Use the previous value or replace the call with a named state change.")
          .Case("LCPP020", "Use a loop, break, continue or an early return. For cleanup, use RAII or "
                           "lcpp::defer.")
          .Case("LCPP021", "Keep a typed pointer or Lease. Only a local variable may hold the direct "
                           "result of an authorized allocation as void *.")
          .Case("LCPP022", "Declare the binding const or constexpr. For mutable state, keep a local "
                           "Owner and pass a Lease explicitly.")
          .Case("LCPP023", "Use static dispatch with templates, composition or a typed callback.")
          .Case("LCPP024", "Use a compile-time type trait or an explicit tag and a checked alternative.")
          .Case("LCPP025", "Return a status or result value. Use RAII or lcpp::defer for cleanup.")
          .Case("LCPP026", "Use a scoped allocator or a class-specific allocation function.")
          .Case("LCPP027", "Make mutation explicit through a non-const operation or a writable Lease.")
          .Case("LCPP028", "Pass the argument explicitly or provide an overload with a clear default.")
          .Case("LCPP029", "Use a typed parameter pack or a type-checked formatting interface.")
          .Case("LCPP030", "Use a tagged representation such as std::variant or a typed storage slot.")
          .Case("LCPP031", "Preserve cv qualifiers. Request mutable access from the Owner.")
          .Case("LCPP101", "Save independent data before transfer. A consumed binding cannot be reused.")
          .Case("LCPP102", "Return from the consuming path or limit this use to a live path.")
          .Case("LCPP103", "Create a fresh binding or use a reusable storage slot.")
          .Case("LCPP104", "Transfer a whole mutable local or use a named extraction operation.")
          .Case("LCPP105",
                "Choose the order explicitly. Put each conflicting operation in a separate statement.")
          .Case("LCPP106", "Isolate transfers in a synchronous nonthrowing function.")
          .Case("LCPP107", "Return independent data or transfer ownership. Keep borrowed storage within "
                           "its lifetime.")
          .Case("LCPP108", "Read an independent value or pass the Lease by value.")
          .Default("");
  if (!hint.empty())
    note(loc, hint);
  return true;
}
void Check::note(SourceLocation loc, llvm::StringRef message, SourceRange range) {
  auto &d = ctx.getDiagnostics();
  auto diag = d.Report(loc, d.getCustomDiagID(DiagnosticsEngine::Note, "%0"));
  diag << message;
  if (range.isValid())
    diag << range;
}
bool Check::deferGuard(QualType type) {
  auto *spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl());
  if (!spec)
    return false;
  auto *t = spec->getSpecializedTemplate();
  return name(t) == "lcpp::defer_guard" &&
         pathFor(ctx.getSourceManager(), t->getLocation()) == scope.sdk / "limited_cpp/defer.hpp";
}

bool Check::unsafeCast(const FunctionDecl *f) {
  if (!f || !f->getIdentifier() || f->getName() != "unsafe_reinterpret_cast")
    return false;
  auto *t = f->getPrimaryTemplate();
  return t && name(t) == "lcpp::unsafe_reinterpret_cast" &&
         f->getTemplateSpecializationKind() != TSK_ExplicitSpecialization &&
         f->hasAttr<AnnotateAttr>() &&
         pathFor(ctx.getSourceManager(), t->getLocation()) == scope.sdk / "limited_cpp/unsafe.hpp";
}

bool Check::primitive(const FunctionDecl *f) {
  if (!f || !f->getIdentifier() || f->getName() != "move")
    return false;
  auto *t = f->getPrimaryTemplate();
  return t && name(t) == "lcpp::move" && f->getNumParams() == 1 && f->hasAttr<AnnotateAttr>() &&
         pathFor(ctx.getSourceManager(), t->getLocation()) == scope.sdk / "limited_cpp/move.hpp";
}

bool Check::exchange(const FunctionDecl *f) {
  if (!f || !f->getIdentifier() || f->getName() != "swap")
    return false;
  auto *t = f->getPrimaryTemplate();
  return t && name(t) == "lcpp::swap" && f->getNumParams() == 2 && f->hasAttr<AnnotateAttr>() &&
         pathFor(ctx.getSourceManager(), t->getLocation()) == scope.sdk / "limited_cpp/swap.hpp";
}

namespace {
bool denied(const NamedDecl *d) {
  static const llvm::StringSet<> types = {"mutex",
                                          "recursive_mutex",
                                          "timed_mutex",
                                          "recursive_timed_mutex",
                                          "shared_mutex",
                                          "shared_timed_mutex",
                                          "condition_variable",
                                          "condition_variable_any",
                                          "thread",
                                          "jthread",
                                          "atomic",
                                          "atomic_flag",
                                          "atomic_ref",
                                          "shared_ptr",
                                          "weak_ptr",
                                          "lock_guard",
                                          "unique_lock",
                                          "scoped_lock",
                                          "shared_lock",
                                          "once_flag",
                                          "future",
                                          "shared_future",
                                          "promise",
                                          "packaged_task"};
  return d && d->getIdentifier() && stdName(d) && types.contains(d->getName());
}
bool forbidden(QualType t);
bool deniedArg(const TemplateArgument &arg) {
  if (arg.getKind() == TemplateArgument::Type)
    return forbidden(arg.getAsType());
  if (arg.getKind() == TemplateArgument::Pack)
    for (auto &item : arg.pack_elements())
      if (deniedArg(item))
        return true;
  return false;
}
bool refSignature(QualType t) {
  if (t.isNull())
    return false;
  if (t->isReferenceType())
    return true;
  if (t->isPointerType() || t->isMemberPointerType())
    return refSignature(t->getPointeeType());
  if (auto *proto = t->getAs<FunctionProtoType>()) {
    if (refSignature(proto->getReturnType()))
      return true;
    for (auto p : proto->param_types())
      if (refSignature(p))
        return true;
  }
  return false;
}
bool forbidden(QualType t) {
  if (t.isNull())
    return false;
  t = t.getCanonicalType();
  if (t->isPointerType() || t->isReferenceType())
    return forbidden(t->getPointeeType());
  if (auto *a = dyn_cast<ArrayType>(t))
    return forbidden(a->getElementType());
  if (auto *d = t->getAsCXXRecordDecl()) {
    if (denied(d))
      return true;
    if (auto *spec = dyn_cast<ClassTemplateSpecializationDecl>(d))
      for (auto &arg : spec->getTemplateArgs().asArray())
        if (deniedArg(arg))
          return true;
  }
  return false;
}
bool viaLeaseAccess(const Expr *e) {
  while (e) {
    e = e->IgnoreParenImpCasts();
    if (auto *m = dyn_cast<MemberExpr>(e)) {
      if (m->isArrow() && (isLeaseTemplate(m->getBase()->getType(), "lease::access::proxy") ||
                           isLeaseTemplate(m->getBase()->getType(), "lease::access::write_arrow")))
        return true;
      e = m->getBase();
      continue;
    }
    if (auto *u = dyn_cast<UnaryOperator>(e); u && u->getOpcode() == UO_Deref) {
      e = u->getSubExpr();
      continue;
    }
    if (auto *op = dyn_cast<CXXOperatorCallExpr>(e)) {
      auto k = op->getOperator();
      if ((k == OO_Arrow || k == OO_Star || k == OO_Subscript) && op->getNumArgs() > 0) {
        auto bt = op->getArg(0)->getType();
        if (isLeaseTemplate(bt, "lease::access::proxy") ||
            isLeaseTemplate(bt, "lease::access::write_arrow"))
          return true;
        e = op->getArg(0);
        continue;
      }
    }
    if (auto *sub = dyn_cast<ArraySubscriptExpr>(e)) {
      e = sub->getBase();
      continue;
    }
    if (auto *c = dyn_cast<CXXMemberCallExpr>(e)) {
      auto *m = c->getMethodDecl();
      if (m && m->isOverloadedOperator() &&
          (m->getOverloadedOperator() == OO_Arrow || m->getOverloadedOperator() == OO_Star)) {
        auto bt = c->getImplicitObjectArgument()->getType();
        if (isLeaseTemplate(bt, "lease::access::proxy") ||
            isLeaseTemplate(bt, "lease::access::write_arrow"))
          return true;
      }
    }
    break;
  }
  return false;
}
bool assignment(const FunctionDecl *f) {
  return f && f->isOverloadedOperator() && f->getOverloadedOperator() == OO_Equal;
}
// A dependent defaulted special member cannot be classified as trivial yet.
// Exempt only its signature here. Calls still require a concrete POD assignment.
bool assignmentSignature(const FunctionDecl *f) {
  auto *m = dyn_cast_or_null<CXXMethodDecl>(f);
  return m && assignment(m) &&
         (m->isDeletedAsWritten() ||
          (m->isDefaulted() && m->isDependentContext() &&
           (m->isCopyAssignmentOperator() || m->isMoveAssignmentOperator())) ||
          podAssignment(m));
}
bool special(const ParmVarDecl *p) {
  auto *f = dyn_cast<FunctionDecl>(p->getDeclContext());
  if (!f || !f->getNumParams() || f->getParamDecl(0) != p)
    return false;
  auto *c = dyn_cast<CXXConstructorDecl>(f);
  auto *m = dyn_cast<CXXMethodDecl>(f);
  return (c && c->isCopyOrMoveConstructor()) ||
         (m && assignmentSignature(m) &&
          (m->isCopyAssignmentOperator() || m->isMoveAssignmentOperator()));
}

// These expressions have no ordinary enclosing function CFG.
struct OutsideFunction : ConstEvaluatedExprVisitor<OutsideFunction> {
  Check &ck;
  explicit OutsideFunction(Check &c) : ConstEvaluatedExprVisitor(c.ctx), ck(c) {}
  void VisitCallExpr(const CallExpr *e) {
    if (ck.exchange(e->getDirectCallee()))
      ck.report(e->getExprLoc(), "LCPP008", "swap requires function-local bindings");
    if (ck.primitive(e->getDirectCallee()))
      ck.report(e->getExprLoc(), "LCPP104", "consumption requires a function-local binding");
    VisitStmt(e);
  }
};

bool standardExchange(const CallExpr *call, const FunctionDecl *callee) {
  auto matches = [](const NamedDecl *d) {
    return d->getIdentifier() && d->getName() == "exchange" && stdName(d);
  };
  if (callee)
    return matches(callee);
  // A qualified call in an uninstantiated template can already be unambiguous.
  // If ADL can select a user overload, wait for the specialization instead.
  auto *lookup = dyn_cast<UnresolvedLookupExpr>(call->getCallee()->IgnoreParenImpCasts());
  if (!lookup || lookup->requiresADL() || lookup->decls_begin() == lookup->decls_end())
    return false;
  for (auto *d : lookup->decls())
    if (!matches(d->getUnderlyingDecl()))
      return false;
  return true;
}

class Visitor : public RecursiveASTVisitor<Visitor> {
  Check &ck;
  std::set<FunctionDecl *> analyzed;
  std::set<const Expr *> directPrimitives;
  std::set<const Expr *> indexedArrays;
  // Use the current visitor path. Building a translation-unit parent map would
  // also walk all the library headers outside the business roots.
  llvm::SmallVector<const Stmt *, 32> path;
  llvm::SmallPtrSet<const Stmt *, 8> unevaluated;

  bool inUnevaluatedContext() const {
    for (auto *s : path)
      if (isa<UnaryExprOrTypeTraitExpr, CXXNoexceptExpr, RequiresExpr>(s) ||
          unevaluated.contains(s))
        return true;
    return false;
  }

  bool discardedExchange() const {
    if (inUnevaluatedContext())
      return false;
    // Only transparent wrappers, the selected conditional arm and the right
    // operand of a built-in comma propagate the outer use of the old value.
    for (size_t i = path.size(); i > 1; --i) {
      auto *child = path[i - 1];
      auto *parent = path[i - 2];
      if (isa<ExprWithCleanups, CXXBindTemporaryExpr, MaterializeTemporaryExpr,
              ImplicitCastExpr, ParenExpr, ConstantExpr, StmtExpr>(parent))
        continue;
      // C++14 materializes an elidable copy in a class-valued conditional.
      if (auto *ctor = dyn_cast<CXXConstructExpr>(parent); ctor && ctor->isElidable())
        continue;
      if (auto *cast = dyn_cast<ExplicitCastExpr>(parent))
        return cast->getType()->isVoidType();
      if (auto *cond = dyn_cast<ConditionalOperator>(parent)) {
        if (child == cond->getCond())
          return false;
        continue;
      }
      if (auto *op = dyn_cast<BinaryOperator>(parent)) {
        if (op->getOpcode() != BO_Comma)
          return false;
        if (child == op->getLHS())
          return true;
        continue;
      }
      if (auto *block = dyn_cast<CompoundStmt>(parent);
          block && i > 2 && isa<StmtExpr>(path[i - 3]) && block->body_back() == child)
        continue;
      return statementPosition(parent, child);
    }
    return false;
  }

  static bool statementPosition(const Stmt *parent, const Stmt *child) {
    if (auto *branch = dyn_cast<IfStmt>(parent))
      return child == branch->getThen() || child == branch->getElse() || child == branch->getInit();
    if (auto *loop = dyn_cast<ForStmt>(parent))
      return child == loop->getInit() || child == loop->getInc() || child == loop->getBody();
    if (auto *loop = dyn_cast<CXXForRangeStmt>(parent))
      return child == loop->getInit() || child == loop->getBody();
    if (auto *loop = dyn_cast<WhileStmt>(parent))
      return child == loop->getBody();
    if (auto *loop = dyn_cast<DoStmt>(parent))
      return child == loop->getBody();
    if (auto *sw = dyn_cast<SwitchStmt>(parent))
      return child == sw->getInit() || child == sw->getBody();
    if (auto *label = dyn_cast<SwitchCase>(parent))
      return child == label->getSubStmt();
    return isa<CompoundStmt, LabelStmt, AttributedStmt>(parent);
  }

  void checkAssignmentResult(SourceLocation loc) {
    if (inUnevaluatedContext())
      return;
    for (size_t i = path.size(); i > 1; --i) {
      auto *child = path[i - 1];
      auto *parent = path[i - 2];
      if (isa<ExprWithCleanups, ParenExpr>(parent))
        continue;
      // The final expression in a GNU statement expression supplies its result.
      if (auto *block = dyn_cast<CompoundStmt>(parent);
          block && i > 2 && isa<StmtExpr>(path[i - 3]) && block->body_back() == child)
        break;
      if (statementPosition(parent, child))
        return;
      break;
    }
    ck.report(loc, "LCPP005", "assignment must stand alone. Its result cannot be used");
  }
  void type(SourceLocation l, QualType t, bool exempt = false) {
    if (t.isNull() || !ck.business(l))
      return;
    if (!exempt && refSignature(t))
      ck.report(l, "LCPP001", "business reference forbidden; declare a value, pointer or Lease");
    if (forbidden(t))
      ck.report(l, "LCPP002", "forbidden synchronization or shared ownership type");
  }
  void requireLifetime(SourceLocation loc, llvm::StringRef op) {
    auto it = ck.scope.lifetime.find(op.str());
    if (it == ck.scope.lifetime.end() || !within(pathFor(ck.ctx.getSourceManager(), loc), it->second))
      ck.report(loc, "LCPP014", "module lacks " + op.str() + " permission");
  }

  // The ranges customization points are objects. Match the public variable
  // (including copies) rather than relying on vendor-specific functor names.
  static bool rangesDestroy(const NamedDecl *d) {
    if (!d || !d->getIdentifier())
      return false;
    auto n = d->getName();
    return (n == "destroy_at" || n == "destroy" || n == "destroy_n") &&
           name(d).find("std::ranges::") == 0;
  }

  static bool defaultDelete(const FunctionDecl *f) {
    auto *m = dyn_cast_or_null<CXXMethodDecl>(f);
    return m && m->getOverloadedOperator() == OO_Call &&
           standardType(m->getParent()) == "default_delete";
  }

  void manualCleanup(SourceLocation l) {
    ck.report(l, "LCPP014",
              "manual cleanup must use lcpp::destroy_at and lcpp::deallocate for matching SDK storage. "
              "Keep new allocations in a matching RAII Owner");
  }

  bool sdkCleanup(const FunctionDecl *f) {
    auto *t = f->getPrimaryTemplate();
    return t && (name(t) == "lcpp::destroy_at" || name(t) == "lcpp::deallocate") &&
           pathFor(ck.ctx.getSourceManager(), t->getLocation()) ==
               ck.scope.sdk / "limited_cpp/storage.hpp";
  }

  static llvm::StringRef lifetimeOp(const FunctionDecl *f) {
    if (!f)
      return {};
    if (f->isOverloadedOperator()) {
      switch (f->getOverloadedOperator()) {
      case OO_New:
      case OO_Array_New:
        return "allocate";
      case OO_Delete:
      case OO_Array_Delete:
        return "deallocate";
      default:
        return {};
      }
    }
    if (!f->getIdentifier())
      return {};
    if (auto *m = dyn_cast<CXXMethodDecl>(f)) {
      auto kind = standardType(m->getParent());
      if (kind != "allocator" && kind != "__new_allocator" && kind != "allocator_traits" &&
          kind != "polymorphic_allocator")
        return {};
      return llvm::StringSwitch<llvm::StringRef>(f->getName())
          .Case("allocate", "allocate")
          .Case("deallocate", "deallocate")
          .Case("construct", "construct")
          .Case("destroy", "destroy")
          .Default("");
    }
    auto q = name(f);
    if (q == "lcpp::allocate" || q == "malloc" || q == "calloc" || q == "aligned_alloc")
      return "allocate";
    if (q == "lcpp::deallocate" || q == "free")
      return "deallocate";
    if (q == "lcpp::construct_at" || (stdName(f) && f->getName() == "construct_at"))
      return "construct";
    if (q == "lcpp::destroy_at" ||
        (stdName(f) &&
         (f->getName() == "destroy_at" || f->getName() == "destroy" || f->getName() == "destroy_n")))
      return "destroy";
    return {};
  }

  // Check stored bindings, leaving transient ABI conversions and placement new alone.
  static bool storesVoidPointer(QualType t) {
    t = t.getNonReferenceType().getCanonicalType();
    // Peel mixed layers such as void *(*slots)[4]. Stop at function types.
    for (;;) {
      if (auto *array = dyn_cast<ArrayType>(t))
        t = array->getElementType();
      else if (auto *ptr = dyn_cast<PointerType>(t))
        t = ptr->getPointeeType();
      else
        return false;
      if (t->isVoidType())
        return true;
    }
  }

  static bool deallocation(const FunctionDecl *f) {
    auto op = f->getOverloadedOperator();
    return op == OO_Delete || op == OO_Array_Delete;
  }

  void checkBinding(const ValueDecl *d) {
    auto loc = d->getLocation();
    if (!ck.business(loc) || !storesVoidPointer(d->getType()))
      return;
    // C++ fixes the first parameter of a class deallocation function to void*.
    if (auto *param = dyn_cast<ParmVarDecl>(d))
      if (auto *m = dyn_cast<CXXMethodDecl>(param->getDeclContext());
          m && deallocation(m) && m->getParamDecl(0) == param)
        return;
    auto *v = dyn_cast<VarDecl>(d);
    if (v && v->isLocalVarDecl() && v->hasLocalStorage() && !v->isInitCapture() &&
        v->getType()->isVoidPointerType() && v->hasInit()) {
      const Expr *init = v->getInit()->IgnoreParenImpCasts();
      if (auto *list = dyn_cast<InitListExpr>(init); list && list->getNumInits() == 1)
        init = list->getInit(0)->IgnoreParenImpCasts();
      // checkLifetimeCall independently enforces ALLOCATE at this call site.
      if (auto *call = dyn_cast<CallExpr>(init); call && call->getType()->isVoidPointerType()) {
        auto *f = call->getDirectCallee();
        if (lifetimeOp(f) == "allocate" && !f->isReservedGlobalPlacementOperator())
          return;
      }
    }
    ck.report(loc, "LCPP021", "pointer binding resolves to void outside a direct allocation");
  }

  // Also cover global initializers and temporary owners without a CFG binding.
  void checkDirectAdoption(const Expr *e) {
    auto *p = adoptedPointer(e);
    if (!p)
      return;
    auto *call = dyn_cast<CallExpr>(p->IgnoreParenImpCasts());
    if (!call)
      return;
    auto *m = dyn_cast_or_null<CXXMethodDecl>(call->getDirectCallee());
    if (methodEffect(m) == Effect::BorrowStorage)
      ck.report(p->getExprLoc(), "LCPP016", "unique_ptr cannot adopt borrowed storage");
  }

  void checkLifetimeCall(CallExpr *c, const FunctionDecl *f) {
    auto loc = c->getExprLoc();
    if (isa_and_nonnull<CXXDestructorDecl>(f)) {
      auto *obj = receiver(c);
      if (obj && viaLeaseAccess(obj))
        ck.report(loc, "LCPP108", "a Lease never permits destruction of the target");
      else
        ck.report(loc, "LCPP014", "explicit destructor call bypasses object lifetime tracking");
      return;
    }
    if (defaultDelete(f) || (f && name(f) == "realloc")) {
      manualCleanup(loc);
      directPrimitives.insert(c->getCallee()->IgnoreParenImpCasts());
      return;
    }
    auto op = lifetimeOp(f);
    if (op.empty())
      return;
    directPrimitives.insert(c->getCallee()->IgnoreParenImpCasts());
    if ((op == "destroy" || op == "deallocate") && !sdkCleanup(f)) {
      manualCleanup(loc);
      return;
    }
    requireLifetime(loc, op);
    if (op != "allocate" && c->getNumArgs()) {
      unsigned index = name(f) == "lcpp::deallocate" ? 1 : 0;
      if (auto *m = dyn_cast<CXXMethodDecl>(f))
        if (standardType(m->getParent()) == "allocator_traits")
          index = 1;
      if (index < c->getNumArgs() && viaLeaseAccess(c->getArg(index)))
        ck.report(loc, "LCPP108", "a Lease never grants control over object lifetime");
    }
  }
  void effects(const Stmt *s) {
    if (!s || isa<LambdaExpr, UnaryExprOrTypeTraitExpr, CXXNoexceptExpr>(s))
      return;
    if (auto *init = dyn_cast<CXXConstructExpr>(s);
        init && init->getConstructor()->isCopyConstructor()) {
      if (ck.report(init->getExprLoc(), "LCPP007",
                    "direct copy construction inside move; transfer the resource or default the move"))
        ck.note(init->getConstructor()->getLocation(), "selected copy constructor");
    }
    bool alloc = false;
    if (auto *n = dyn_cast<CXXNewExpr>(s))
      alloc = n->getOperatorNew() && !n->getOperatorNew()->isReservedGlobalPlacementOperator();
    if (auto *c = dyn_cast<CallExpr>(s))
      if (auto *f = c->getDirectCallee()) {
        auto q = name(f);
        alloc = lifetimeOp(f) == "allocate" || q == "malloc" || q == "calloc" || q == "realloc" ||
                q == "aligned_alloc" || q == "operator new" || q == "operator new[]" ||
                q == "std::make_unique" || q == "std::make_shared" || q == "std::allocate_shared";
      }
    if (alloc)
      ck.report(s->getBeginLoc(), "LCPP007", "direct allocation in a move constructor");
    for (auto *sub : s->children())
      effects(sub);
  }
  // The copy/move source often already has type "const Base" after Sema.
  // Look through the implicit conversion, keeping explicit constructions intact.
  void checkSlice(QualType target, const Expr *arg, bool range = false) {
    auto *base = target->getAsCXXRecordDecl();
    if (!base || !base->hasDefinition() || arg->isTypeDependent())
      return;
    if (range)
      arg = arg->IgnoreUnlessSpelledInSource();
    auto source = arg->IgnoreParenImpCasts()->getType();
    if (range) {
      if (source->isArrayType())
        source = ck.ctx.getBaseElementType(source);
      else if (source->isPointerType())
        source = source->getPointeeType();
      else if (auto *call = dyn_cast<CXXMemberCallExpr>(arg->IgnoreParenImpCasts())) {
        auto *m = call->getMethodDecl();
        if (methodEffect(m) != Effect::BorrowStorage)
          return;
        source = cast<ClassTemplateSpecializationDecl>(m->getParent())->getTemplateArgs()[0].getAsType();
      } else
        return;
    }
    auto *derived = source->getAsCXXRecordDecl();
    if (derived && derived->hasDefinition() && derived->isDerivedFrom(base) &&
        ck.report(arg->getExprLoc(), "LCPP011",
                  "constructing '" + name(base) + "' by value slices '" + name(derived) + "'"))
      ck.note(derived->getLocation(), "derived type declared here");
  }

  void checkInsertion(const CXXMemberCallExpr *call, const CXXMethodDecl *m) {
    auto *value = insertedValue(call);
    if (!value)
      return;
    auto target = elementType(m->getParent());
    checkSlice(target, value);
    auto op = m->getName();
    auto count = call->getNumArgs();
    if (count >= 2 && (op == "insert" || op == "assign" || op == "insert_after"))
      checkSlice(target, call->getArg(count - 2), true);
  }

  void checkOperator(const FunctionDecl *f, SourceLocation loc, bool call) {
    if (!f || !f->isOverloadedOperator())
      return;
    llvm::StringRef reason;
    switch (f->getOverloadedOperator()) {
    case OO_Comma:
      reason = "an overloaded comma can hide extra work. Use separate statements or a named operation.";
      break;
    case OO_AmpAmp:
    case OO_PipePipe:
      reason = "overloaded logical operators evaluate both arguments. Use explicit operator bool() and "
               "built-in short-circuiting.";
      break;
    case OO_Amp:
      // A member's implicit object supplies the first operand.
      if (f->getNumParams() != (isa<CXXMethodDecl>(f) ? 0u : 1u))
        return;
      reason = "overloaded unary & can return a different address. Use built-in address-of or a named "
               "accessor.";
      break;
    default:
      return;
    }
    std::string action = call ? "cannot call " : "cannot declare ";
    if (!ck.report(loc, "LCPP010", action + name(f) + " in business code"))
      return;
    if (call)
      ck.note(f->getLocation(), "selected overload declared here");
    ck.note(loc, reason);
  }

  void function(FunctionDecl *f) {
    if (!f || !ck.business(f->getLocation()) || !analyzed.insert(f).second)
      return;
    checkOperator(f, f->getLocation(), false);
    if (!f->isImplicit()) {
      if (auto *m = dyn_cast<CXXMethodDecl>(f)) {
        if (m->isVirtual())
          ck.report(m->getLocation(), "LCPP023", "virtual methods are forbidden in business code");
      } else if (deallocation(f) || f->getOverloadedOperator() == OO_New ||
                 f->getOverloadedOperator() == OO_Array_New) {
        ck.report(f->getLocation(), "LCPP026", "global allocation overload affects the entire program");
      }
      if (f->isVariadic())
        ck.report(f->getEllipsisLoc(), "LCPP029", "C-style variadic function declaration");
    }
    bool allowedAssignment = assignmentSignature(f);
    if (assignment(f) && !allowedAssignment)
      ck.report(f->getLocation(), "LCPP005",
                "object assignment is forbidden; delete operator= or use a named operation");
    type(f->getLocation(), f->getReturnType(), allowedAssignment);
    for (auto *p : f->parameters()) {
      if (p->hasDefaultArg() && !p->hasInheritedDefaultArg())
        ck.report(p->getLocation(), "LCPP028", "default function argument hides an input");
      checkBinding(p);
      type(p->getLocation(), p->getType(), special(p));
    }
    // Only the first declaration can carry explicit. For explicit(expr),
    // defer the check until Clang has evaluated the condition.
    if (!f->isImplicit() && !f->isDeleted() && f->isFirstDecl()) {
      if (auto *ctor = dyn_cast<CXXConstructorDecl>(f)) {
        if (!ctor->isCopyOrMoveConstructor() && ctor->getNumParams() &&
            ctor->getMinRequiredArguments() <= 1 &&
            ctor->getExplicitSpecifier().getKind() == ExplicitSpecKind::ResolvedFalse)
          ck.report(ctor->getLocation(), "LCPP009",
                    "a single argument can implicitly construct '" + name(ctor->getParent()) + "'");
      } else if (auto *op = dyn_cast<CXXConversionDecl>(f)) {
        if (op->getExplicitSpecifier().getKind() == ExplicitSpecKind::ResolvedFalse)
          ck.report(op->getLocation(), "LCPP009",
                    "implicit conversion from '" + name(op->getParent()) + "' to '" +
                        op->getConversionType().getAsString() + "' hides a user-defined operation");
      }
    }
    if (f->isDeleted() || f->isDependentContext())
      return;
    auto *proto = f->getType()->getAs<FunctionProtoType>();
    bool resolved = proto && !isUnresolvedExceptionSpec(proto->getExceptionSpecType());
    if (auto *c = dyn_cast<CXXConstructorDecl>(f); c && c->isMoveConstructor()) {
      if (c->getParamDecl(0)->getType()->getPointeeType().hasQualifiers())
        ck.report(c->getLocation(), "LCPP004", "cv-qualified rvalue constructor must be deleted");
      if (resolved && !nonthrow(c))
        ck.report(c->getLocation(), "LCPP004", "move construction must be noexcept");
      if (c->doesThisDeclarationHaveABody()) {
        for (auto *init : c->inits())
          effects(init->getInit());
        effects(c->getBody());
      }
    }
    if (isa<CXXDestructorDecl>(f) && resolved && !nonthrow(f))
      ck.report(f->getLocation(), "LCPP007", "destruction must be noexcept");
    if (f->doesThisDeclarationHaveABody() && !f->isDefaulted() && f->getBody())
      ck.flow(f);
  }
  void moveConstruction(const Stmt *s, SourceLocation l) {
    if (!s)
      return;
    if (auto *init = dyn_cast<CXXConstructExpr>(s)) {
      auto *ctor = init->getConstructor();
      if (!ctor->isMoveConstructor() || !nonthrow(ctor)) {
        if (ck.report(l, "LCPP004",
                      "transfer requires a genuine nonthrowing move constructor without copy fallback"))
          ck.note(ctor->getLocation(), "selected constructor declared here");
      }
      return;
    }
    for (auto *sub : s->children())
      moveConstruction(sub, l);
  }

public:
  explicit Visitor(Check &c) : ck(c) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool dataTraverseStmtPre(Stmt *s) {
    if (isa<GotoStmt, IndirectGotoStmt>(s) ||
        (isa<GCCAsmStmt>(s) && cast<GCCAsmStmt>(s)->isAsmGoto())) {
      if (ck.business(s->getBeginLoc()))
        ck.report(s->getBeginLoc(), "LCPP020", "goto is forbidden in business code");
    }
    path.push_back(s);
    return true;
  }
  bool dataTraverseStmtPost(Stmt *) {
    path.pop_back();
    return true;
  }
  bool VisitDecltypeTypeLoc(DecltypeTypeLoc loc) {
    unevaluated.insert(loc.getUnderlyingExpr());
    return true;
  }
  bool TraverseDecl(Decl *d) {
    if (!d)
      return true;
    if (!isa<TranslationUnitDecl, NamespaceDecl, LinkageSpecDecl, ExportDecl>(d) &&
        !ck.business(d->getLocation()))
      return true;
    return RecursiveASTVisitor<Visitor>::TraverseDecl(d);
  }
  bool VisitCXXRecordDecl(CXXRecordDecl *r) {
    if (r->isImplicit() || !r->isThisDeclarationADefinition() || !ck.business(r->getLocation()))
      return true;
    if (r->isUnion())
      ck.report(r->getLocation(), "LCPP030", "raw union has no checked active member");
    for (auto &base : r->bases()) {
      auto *parent = base.getType()->getAsCXXRecordDecl();
      if (base.isVirtual() || (parent && parent->hasDefinition() && parent->isPolymorphic()))
        ck.report(base.getBeginLoc(), "LCPP023", "virtual or polymorphic base in business code");
    }
    return true;
  }
  bool VisitMemberExpr(MemberExpr *e) {
    auto *field = dyn_cast<FieldDecl>(e->getMemberDecl());
    if (field && field->getParent()->isUnion() && ck.business(e->getMemberLoc()))
      ck.report(e->getMemberLoc(), "LCPP030", "unchecked union member access");
    return true;
  }
  bool VisitFunctionProtoTypeLoc(FunctionProtoTypeLoc loc) {
    if (loc.getTypePtr()->isVariadic()) {
      auto ellipsis = loc.getTypePtr()->getEllipsisLoc();
      if (ck.business(ellipsis))
        ck.report(ellipsis, "LCPP029", "C-style variadic function type");
    }
    return true;
  }
  bool VisitCXXTypeidExpr(CXXTypeidExpr *e) {
    if (ck.business(e->getBeginLoc()))
      ck.report(e->getBeginLoc(), "LCPP024", "typeid is forbidden in business code");
    return true;
  }
  bool VisitCXXTryStmt(CXXTryStmt *s) {
    if (ck.business(s->getTryLoc()))
      ck.report(s->getTryLoc(), "LCPP025", "exception handlers are forbidden in business code");
    return true;
  }
  bool VisitCXXThrowExpr(CXXThrowExpr *e) {
    if (ck.business(e->getThrowLoc()))
      ck.report(e->getThrowLoc(), "LCPP025", "throw is forbidden in business code");
    return true;
  }
  bool VisitFunctionDecl(FunctionDecl *f) {
    function(f);
    return true;
  }
  bool VisitVarDecl(VarDecl *v) {
    if (!v->isImplicit() && !isa<ParmVarDecl>(v)) {
      if (v->getStorageDuration() == SD_Static && !v->getType().isConstQualified() &&
          ck.business(v->getLocation()))
        ck.report(v->getLocation(), "LCPP022", "static storage requires a const binding");
      checkBinding(v);
      type(v->getLocation(), v->getType());
      if (ck.business(v->getLocation()) && isLeaseTemplate(v->getType(), "lease::access::write_arrow"))
        ck.report(v->getLocation(), "LCPP108",
                  "cannot store transient lease write_arrow; access members directly");
      if (v->hasGlobalStorage() && !v->isLocalVarDecl() && v->hasInit())
        OutsideFunction(ck).Visit(v->getInit());
    }
    return true;
  }
  bool VisitParmVarDecl(ParmVarDecl *p) {
    checkBinding(p);
    type(p->getLocation(), p->getType(), special(p));
    return true;
  }
  bool VisitFieldDecl(FieldDecl *d) {
    if (!d->isImplicit()) {
      if (d->isMutable() && ck.business(d->getLocation()))
        ck.report(d->getLocation(), "LCPP027", "mutable field hides mutation through a const object");
      checkBinding(d);
      type(d->getLocation(), d->getType());
      if (ck.business(d->getLocation()) && isLeaseTemplate(d->getType(), "lease::access::write_arrow"))
        ck.report(d->getLocation(), "LCPP108",
                  "cannot store transient lease write_arrow; access members directly");
    }
    return true;
  }
  bool VisitTypedefNameDecl(TypedefNameDecl *d) {
    type(d->getLocation(), d->getUnderlyingType());
    return true;
  }
  bool VisitLambdaExpr(LambdaExpr *e) {
    if (!ck.business(e->getBeginLoc()))
      return true;
    if (e->isMutable())
      ck.report(e->getBeginLoc(), "LCPP027", "mutable lambda hides state changes in its captures");
    bool ref = e->getCaptureDefault() == LCD_ByRef;
    for (auto &c : e->captures()) {
      ref |= c.getCaptureKind() == LCK_ByRef;
      if (c.capturesVariable() && storesVoidPointer(c.getCapturedVar()->getType()))
        ck.report(c.getLocation(), "LCPP021", "cannot capture a pointer binding that resolves to void");
    }
    if (ref)
      ck.report(e->getBeginLoc(), "LCPP003", "capture by value, not by reference");
    auto *call = e->getCallOperator();
    function(call);
    // Lambda records are implicit and normal declaration traversal skips them.
    if (auto *tmpl = call->getDescribedFunctionTemplate()) {
      for (auto *spec : tmpl->specializations()) {
        if (!spec->doesThisDeclarationHaveABody() || analyzed.count(spec))
          continue;
        function(spec);
        TraverseStmt(spec->getBody());
      }
    }
    return true;
  }
  bool VisitTemplateSpecializationTypeLoc(TemplateSpecializationTypeLoc loc) {
    if (ck.business(loc.getBeginLoc()) &&
        denied(loc.getTypePtr()->getTemplateName().getAsTemplateDecl()))
      ck.report(loc.getBeginLoc(), "LCPP002", "forbidden ownership or synchronization template");
    return true;
  }
  bool VisitTagTypeLoc(TagTypeLoc loc) {
    if (ck.business(loc.getBeginLoc()) && denied(loc.getDecl()))
      ck.report(loc.getBeginLoc(), "LCPP002", "forbidden ownership or synchronization type");
    return true;
  }
  bool VisitArraySubscriptExpr(ArraySubscriptExpr *e) {
    // RecursiveASTVisitor visits the subscript before its implicit array decay.
    indexedArrays.insert(e->getBase()->IgnoreParens());
    return true;
  }
  bool VisitImplicitCastExpr(ImplicitCastExpr *e) {
    if (e->getCastKind() == CK_ArrayToPointerDecay && !indexedArrays.count(e) &&
        ck.business(e->getExprLoc()) && viaLeaseAccess(e->getSubExpr()))
      ck.report(e->getExprLoc(), "LCPP108", "cannot extract a lease array as a raw pointer");
    return true;
  }
  bool VisitBinaryOperator(BinaryOperator *op) {
    auto loc = op->getOperatorLoc();
    auto type = op->getLHS()->getType();
    if (!op->isAssignmentOp() || !ck.business(loc))
      return true;
    checkAssignmentResult(loc);
    if (!type->isPointerType())
      return true;
    if (storesVoidPointer(type)) {
      ck.report(loc, "LCPP021", "cannot reassign a pointer binding that resolves to void");
    } else if (op->getOpcode() == BO_Assign &&
               ck.seen.emplace(loc.getRawEncoding(), "LCPP-PTR").second) {
      auto &d = ck.ctx.getDiagnostics();
      d.Report(loc, d.getCustomDiagID(DiagnosticsEngine::Remark,
                                      "[LCPP-PTR] pointer assignment copies only the address. "
                                      "Check the target lifetime and who owns the previous resource."));
    }
    return true;
  }
  bool VisitUnaryOperator(UnaryOperator *u) {
    if (ck.business(u->getOperatorLoc()) && u->getOpcode() == UO_AddrOf &&
        viaLeaseAccess(u->getSubExpr()))
      ck.report(u->getOperatorLoc(), "LCPP108",
                "cannot extract raw address from a lease; access through the lease directly");
    return true;
  }
  bool VisitCXXPseudoDestructorExpr(CXXPseudoDestructorExpr *e) {
    if (ck.business(e->getExprLoc()))
      ck.report(e->getExprLoc(), "LCPP014", "use destroy_at for explicit lifetime termination");
    return true;
  }
  bool VisitCXXNewExpr(CXXNewExpr *e) {
    auto loc = e->getBeginLoc();
    if (!ck.business(loc))
      return true;
    auto *f = e->getOperatorNew();
    if (!f || !f->isReservedGlobalPlacementOperator())
      requireLifetime(loc, "allocate");
    requireLifetime(loc, "construct");
    return true;
  }
  bool VisitCXXDeleteExpr(CXXDeleteExpr *e) {
    auto loc = e->getBeginLoc();
    if (!ck.business(loc))
      return true;
    manualCleanup(loc);
    auto *arg = e->getArgument()->IgnoreParenImpCasts();
    if (auto *c = dyn_cast<CallExpr>(arg);
        c && isa<CXXMemberCallExpr>(c) &&
        methodEffect(cast<CXXMemberCallExpr>(c)->getMethodDecl()) == Effect::BorrowStorage)
      ck.report(loc, "LCPP015", "delete cannot release borrowed storage");
    return true;
  }
  bool VisitCXXMemberCallExpr(CXXMemberCallExpr *c) {
    auto l = c->getExprLoc();
    if (!ck.business(l))
      return true;
    auto *m = c->getMethodDecl();
    checkDirectAdoption(c);
    checkInsertion(c, m);
    if (m && m->isOverloadedOperator() && m->getOverloadedOperator() == OO_Arrow) {
      auto bt = c->getImplicitObjectArgument()->getType();
      if (isLeaseTemplate(bt, "lease::access::proxy") ||
          isLeaseTemplate(bt, "lease::access::write_arrow"))
        ck.report(l, "LCPP108",
                  "cannot call operator->() explicitly to extract a raw pointer from a lease");
    }
    return true;
  }
  bool VisitExplicitCastExpr(ExplicitCastExpr *e) {
    if (!ck.business(e->getExprLoc()))
      return true;
    auto kind = e->getCastKind();
    if (isa<CXXDynamicCastExpr>(e))
      ck.report(e->getExprLoc(), "LCPP024", "dynamic_cast is forbidden in business code");
    if (isa<CXXConstCastExpr>(e))
      ck.report(e->getExprLoc(), "LCPP031", "const_cast bypasses access qualifiers");
    bool oldStyle = isa<CStyleCastExpr, CXXFunctionalCastExpr>(e) &&
                    (kind == CK_BitCast || kind == CK_LValueBitCast || kind == CK_IntegralToPointer ||
                     kind == CK_PointerToIntegral);
    if (isa<CXXReinterpretCastExpr>(e) || oldStyle)
      ck.report(e->getExprLoc(), "LCPP017", "raw reinterpretation bypasses the checked SDK operation");
    if (e->getTypeAsWritten()->isReferenceType())
      ck.report(e->getExprLoc(), "LCPP006", "reference cast forbidden; use lcpp::move for consumption");
    return true;
  }
  bool VisitCXXForRangeStmt(CXXForRangeStmt *loop) {
    // Clang's normal traversal omits the synthesized element initializer.
    auto *v = loop->getLoopVariable();
    if (v && v->hasInit() && ck.business(v->getLocation()))
      if (auto *init = dyn_cast<CXXConstructExpr>(v->getInit()->IgnoreImplicit()))
        VisitCXXConstructExpr(init);
    return true;
  }
  bool VisitCastExpr(CastExpr *e) {
    // Also cover initializers outside any function CFG.
    if (!ck.business(e->getExprLoc()) || !isBasePointerCast(e))
      return true;
    auto *src = e->getSubExpr()->IgnoreParenImpCasts();
    auto *alloc = dyn_cast<CXXNewExpr>(src);
    auto *member = dyn_cast<CXXMemberCallExpr>(src);
    if (src->getType()->isArrayType() || (alloc && alloc->isArray()) ||
        (member && methodEffect(member->getMethodDecl()) == Effect::BorrowStorage &&
         member->getMethodDecl()->getNameAsString() == "data"))
      if (ck.report(e->getExprLoc(), "LCPP012",
                    "derived array storage cannot be viewed through " + e->getType().getAsString()))
        ck.note(src->getExprLoc(), "derived element range originates here");
    return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr *e) {
    auto l = e->getExprLoc();
    if (!ck.business(l))
      return true;
    auto *c = e->getConstructor();
    if (c->isVariadic())
      ck.report(l, "LCPP029", "C-style variadic constructor call");
    checkDirectAdoption(e);
    if (standardType(c->getParent()) == "default_delete")
      manualCleanup(l);
    if (e->getConstructionKind() == CXXConstructionKind::Complete && e->getNumArgs()) {
      if (c->isCopyOrMoveConstructor())
        checkSlice(e->getType(), e->getArg(0));
      auto elem = elementType(c->getParent());
      if (!elem.isNull() && e->getNumArgs() >= 2 && !isa<CXXDefaultArgExpr>(e->getArg(1))) {
        checkSlice(elem, e->getArg(0), true);
        checkSlice(elem, e->getArg(1));
      }
    }
    if (c->isMoveConstructor() && !nonthrow(c))
      ck.report(l, "LCPP004", "selected move constructor can throw");
    if (c->isCopyConstructor() && e->getNumArgs() && e->getArg(0)->IgnoreParenImpCasts()->isXValue() &&
        !e->isElidable()) {
      if (ck.report(l, "LCPP004", "rvalue would select a copy constructor"))
        ck.note(c->getLocation(), "copy constructor selected here");
    }
    return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr *e) {
    auto l = e->getLocation();
    if (!ck.business(l))
      return true;
    if (forbidden(e->getType()))
      ck.report(l, "LCPP002", "forbidden ownership or synchronization value");
    auto *f = dyn_cast<FunctionDecl>(e->getDecl());
    if (auto *m = dyn_cast_or_null<CXXMethodDecl>(f); m && m->isVirtual())
      ck.report(l, "LCPP023", "pointer to a virtual method hides dispatch");
    if (rangesDestroy(e->getDecl()) || (defaultDelete(f) && !directPrimitives.count(e)))
      manualCleanup(l);
    if (f && !directPrimitives.count(e) && (!lifetimeOp(f).empty() || name(f) == "realloc"))
      ck.report(l, "LCPP014", "lifetime operations must be called directly");
    if (!f || !f->getIdentifier())
      return true;
    if (ck.unsafeCast(f) && !directPrimitives.count(e))
      ck.report(l, "LCPP017", "the unsafe cast function cannot escape its authorized module");
    if (ck.primitive(f) && !directPrimitives.count(e))
      ck.report(l, "LCPP006", "lcpp::move must be called directly; its address cannot escape");
    if ((ck.exchange(f) && !directPrimitives.count(e)) || (stdName(f) && f->getName() == "swap"))
      ck.report(l, "LCPP008", "untracked exchange cannot update local borrow relationships");
    auto n = f->getName();
    bool standard = stdName(f);
    if (standard && ((n == "move" && f->getNumParams() == 1) || n == "forward" || n == "forward_like" ||
                     n == "move_if_noexcept"))
      ck.report(l, "LCPP006", "use lcpp::move(x) to consume a binding");
    if ((standard && (n.starts_with("atomic_") || n == "async" || n == "call_once")) ||
        (f->getDeclContext()->isFileContext() &&
         (n.starts_with("pthread_mutex") || n.starts_with("pthread_cond") ||
          n.starts_with("pthread_rwlock") || n.starts_with("pthread_spin") || n == "pthread_create" ||
          n == "pthread_join")))
      ck.report(l, "LCPP002", "direct synchronization API forbidden");
    return true;
  }
  bool VisitCallExpr(CallExpr *e) {
    auto l = e->getExprLoc();
    if (!ck.business(l))
      return true;
    auto *f = e->getDirectCallee();
    if (auto *m = dyn_cast_or_null<CXXMethodDecl>(f); m && m->isVirtual()) {
      auto *member = dyn_cast<MemberExpr>(e->getCallee()->IgnoreParenImpCasts());
      if (!member || member->performsVirtualDispatch(ck.ctx.getLangOpts()))
        ck.report(l, "LCPP023", "virtual call in business code");
    }
    if (f && f->getIdentifier() && stdName(f) &&
        (f->getName() == "rethrow_exception" || f->getName() == "throw_with_nested"))
      ck.report(l, "LCPP025", "explicit exception propagation in business code");
    auto callee = e->getCallee()->getType();
    if (!f && callee->isSpecificBuiltinType(BuiltinType::BoundMember))
      callee = Expr::findBoundMemberType(e->getCallee());
    // A dependent overload set has no bound type until instantiation.
    // Keep visiting the call; the resolved specialization is checked separately.
    if (!callee.isNull() && callee->isPointerType())
      callee = callee->getPointeeType();
    auto *proto = callee.isNull() ? nullptr : callee->getAs<FunctionProtoType>();
    if ((f && f->isVariadic()) || (proto && proto->isVariadic()))
      ck.report(l, "LCPP029", "C-style variadic call loses argument types");
    if (standardExchange(e, f) && discardedExchange())
      ck.report(l, "LCPP019", "discarded result of std::exchange hides a replacement");
    if (f && f->getIdentifier() && f->getName() == "unsafe_reinterpret_cast" &&
        name(f) == "lcpp::unsafe_reinterpret_cast") {
      directPrimitives.insert(e->getCallee()->IgnoreParenImpCasts());
      if (!ck.unsafeCast(f))
        ck.report(l, "LCPP017", "only the SDK unsafe cast is supported");
      else if (!within(pathFor(ck.ctx.getSourceManager(), l), ck.scope.unsafeReinterpret))
        ck.report(l, "LCPP017", "module lacks reinterpret permission");
      else if (e->getNumArgs() > 1 && !isa<CXXDefaultArgExpr>(e->getArg(1)))
        ck.report(l, "LCPP017", "unsafe cast location must be supplied by the compiler");
    }
    checkLifetimeCall(e, f);
    if (f && stdName(f) && f->getIdentifier() &&
        (f->getName() == "make_unique" || f->getName() == "make_shared") && e->getNumArgs() == 1) {
      auto *args = f->getTemplateSpecializationArgs();
      if (args && args->size() && (*args)[0].getKind() == TemplateArgument::Type)
        checkSlice((*args)[0].getAsType(), e->getArg(0));
    }
    auto *op = dyn_cast<CXXOperatorCallExpr>(e);
    checkOperator(f, op ? op->getOperatorLoc() : l, true);
    auto *method = dyn_cast_or_null<CXXMethodDecl>(f);
    if (method && methodEffect(method) == Effect::BorrowStorage && receiver(e) &&
        viaLeaseAccess(receiver(e)) && !e->isGLValue())
      ck.report(l, "LCPP108", "cannot extract an internal storage handle through a Lease");
    if ((method && method->getIdentifier() && method->getName() == "swap" &&
         !standardType(method->getParent()).empty()) ||
        (method && method->getOverloadedOperator() == OO_Call &&
         name(method).find("std::ranges::") == 0 && name(method).find("swap") != std::string::npos))
      ck.report(l, "LCPP008", "standard exchange bypasses the binding contract");
    // The guard itself has a move constructor even for a copy-only functor.
    // Check the actual callback initialization selected inside the SDK.
    if (f && name(f) == "lcpp::defer" && ck.deferGuard(e->getType())) {
      for (auto *ctor : e->getType()->getAsCXXRecordDecl()->ctors())
        if (!ctor->isCopyOrMoveConstructor())
          for (auto *init : ctor->inits())
            if (init->isMemberInitializer() && init->getMember()->getName() == "callback_")
              moveConstruction(init->getInit(), l);
    }
    if (ck.exchange(f) && e->getNumArgs() == 2) {
      directPrimitives.insert(e->getCallee()->IgnoreParenImpCasts());
      auto t = e->getArg(0)->getType();
      if (auto *r = t->getAsCXXRecordDecl(); r && r->hasDefinition()) {
        for (auto *field : r->getDefinition()->fields()) {
          if (field->getType().isConstQualified() || field->getType()->isReferenceType()) {
            if (ck.report(l, "LCPP008",
                          "cannot safely reconstruct a type with const or reference members"))
              ck.note(field->getLocation(), "member prevents portable replacement");
            break;
          }
        }
        moveConstruction(f->getBody(), l);
      }
    } else if (name(f) == "lcpp::swap")
      ck.report(l, "LCPP008", "only the SDK swap primitive is supported");
    if (addressOfCall(f) && e->getNumArgs() == 1 && viaLeaseAccess(e->getArg(0)))
      ck.report(l, "LCPP108", "cannot extract raw address from a lease");
    if (auto store = assignmentAt(e); store && podAssignment(f)) {
      checkAssignmentResult(store.loc);
      checkSlice(e->getType(), store.rhs);
    } else if (assignment(f))
      ck.report(l, "LCPP005",
                "object assignment forbidden; construct a new binding or use a named operation");
    if (forbidden(e->getType()))
      ck.report(l, "LCPP002", "forbidden synchronization or shared ownership result");
    if (ck.primitive(f)) {
      directPrimitives.insert(e->getCallee()->IgnoreParenImpCasts());
      moveConstruction(f->getBody(), l);
    } else if (name(f) == "lcpp::move")
      ck.report(l, "LCPP006", "only the supplied lcpp::move primitive is supported");
    return true;
  }
};

struct Consumer : ASTConsumer {
  Scope scope;
  explicit Consumer(Scope s) : scope(std::move(s)) {}
  void HandleTranslationUnit(ASTContext &ctx) override {
    if (ctx.getDiagnostics().hasErrorOccurred())
      return;
    Check ck{ctx, scope};
    auto &sm = ctx.getSourceManager();
    auto loc = sm.getLocForStartOfFile(sm.getMainFileID());
    if (!ck.business(loc)) {
      ck.report(loc, "LCPP000", "main source must be under an untrusted business root");
      return;
    }
    Visitor(ck).TraverseDecl(ctx.getTranslationUnitDecl());
  }
};
struct Plugin : PluginASTAction {
  Scope scope;
  ActionType getActionType() override { return AddBeforeMainAction; }
  bool ParseArgs(const CompilerInstance &ci, const std::vector<std::string> &args) override {
    auto invalid = [&] {
      auto &d = ci.getDiagnostics();
      d.Report(
          d.getCustomDiagID(DiagnosticsEngine::Error,
                            "[LCPP000] invalid plugin arguments; supply roots and sdk directories"));
      return false;
    };
    for (auto &s : args) {
      if (s == "audit-unknown") {
        scope.audit = true;
        continue;
      }
      auto [k, v] = llvm::StringRef(s).split('=');
      std::error_code ec;
      auto p = fs::canonical(v.str(), ec);
      if (ec || !fs::is_directory(p, ec))
        return invalid();
      if (k == "roots")
        scope.roots.push_back(p);
      else if (k == "trusted")
        scope.trusted.push_back(p);
      else if (k == "allocate" || k == "deallocate" || k == "construct" || k == "destroy")
        scope.lifetime[k.str()].push_back(p);
      else if (k == "unsafe-reinterpret")
        scope.unsafeReinterpret.push_back(p);
      else if (k == "sdk")
        scope.sdk = p;
      else
        return invalid();
    }
    if (scope.roots.empty() || !fs::is_regular_file(scope.sdk / "limited_cpp/move.hpp"))
      return invalid();
    return true;
  }
  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &, llvm::StringRef) override {
    return std::make_unique<Consumer>(scope);
  }
};
FrontendPluginRegistry::Add<Plugin> registration("lcpp", "Limited C++ contract checks");
} // namespace
} // namespace limited
