#include "check.hpp"
#include <clang/AST/EvaluatedExprVisitor.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendPluginRegistry.h>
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
    it->second =
        within(p, scope.roots) && !within(p, scope.trusted) && p != scope.sdk / "limited_cpp/move.hpp";
  }
  return it->second;
}
bool Check::report(SourceLocation loc, llvm::StringRef code, std::string message) {
  if (!seen.emplace(loc.getRawEncoding(), code.str()).second)
    return false;
  auto &d = ctx.getDiagnostics();
  d.Report(loc, d.getCustomDiagID(DiagnosticsEngine::Error, "[%0] %1")) << code << message;
  return true;
}
void Check::note(SourceLocation loc, llvm::StringRef message) {
  auto &d = ctx.getDiagnostics();
  d.Report(loc, d.getCustomDiagID(DiagnosticsEngine::Note, "%0")) << message;
}
bool Check::primitive(const FunctionDecl *f) {
  if (!f || !f->getIdentifier() || f->getName() != "move")
    return false;
  auto *t = f->getPrimaryTemplate();
  return t && name(t) == "lcpp::move" && f->getNumParams() == 1 && f->hasAttr<AnnotateAttr>() &&
         pathFor(ctx.getSourceManager(), t->getLocation()) == scope.sdk / "limited_cpp/move.hpp";
}

namespace {
bool stdName(const NamedDecl *d) {
  auto *dc = d->getDeclContext();
  while (dc->isInlineNamespace())
    dc = dc->getParent();
  return dc->isStdNamespace();
}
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
bool assignment(const FunctionDecl *f) {
  return f && f->isOverloadedOperator() && f->getOverloadedOperator() == OO_Equal;
}
bool special(const ParmVarDecl *p) {
  auto *f = dyn_cast<FunctionDecl>(p->getDeclContext());
  if (!f || !f->getNumParams() || f->getParamDecl(0) != p)
    return false;
  auto *c = dyn_cast<CXXConstructorDecl>(f);
  auto *m = dyn_cast<CXXMethodDecl>(f);
  return (c && c->isCopyOrMoveConstructor()) ||
         (m && m->isDeletedAsWritten() && (m->isCopyAssignmentOperator() || m->isMoveAssignmentOperator()));
}

// These expressions have no ordinary enclosing function CFG.
struct OutsideFunction : ConstEvaluatedExprVisitor<OutsideFunction> {
  Check &ck;
  explicit OutsideFunction(Check &c) : ConstEvaluatedExprVisitor(c.ctx), ck(c) {}
  void VisitCallExpr(const CallExpr *e) {
    if (ck.primitive(e->getDirectCallee()))
      ck.report(e->getExprLoc(), "LCPP104", "consumption requires a function-local binding");
    VisitStmt(e);
  }
};

class Visitor : public RecursiveASTVisitor<Visitor> {
  Check &ck;
  std::set<FunctionDecl *> analyzed;
  std::set<const Expr *> directMoves;
  void type(SourceLocation l, QualType t, bool exempt = false) {
    if (t.isNull() || !ck.business(l))
      return;
    if (!exempt && refSignature(t))
      ck.report(l, "LCPP001", "business reference forbidden; declare a value, pointer or Lease");
    if (forbidden(t))
      ck.report(l, "LCPP002", "forbidden synchronization or shared ownership type");
  }
  void effects(const Stmt *s) {
    if (!s || isa<LambdaExpr, UnaryExprOrTypeTraitExpr, CXXNoexceptExpr>(s))
      return;
    if (auto *init = dyn_cast<CXXConstructExpr>(s); init && init->getConstructor()->isCopyConstructor()) {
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
        alloc = q == "malloc" || q == "calloc" || q == "realloc" || q == "aligned_alloc" ||
                q == "operator new" || q == "operator new[]" || q == "std::make_unique" ||
                q == "std::make_shared" || q == "std::allocate_shared";
      }
    if (alloc)
      ck.report(s->getBeginLoc(), "LCPP007", "direct allocation in a move constructor");
    for (auto *sub : s->children())
      effects(sub);
  }
  void function(FunctionDecl *f) {
    if (!f || !ck.business(f->getLocation()) || !analyzed.insert(f).second)
      return;
    bool deleted = f->isDeletedAsWritten();
    if (assignment(f) && !deleted)
      ck.report(f->getLocation(), "LCPP005",
                "object assignment is forbidden; delete operator= or use a named operation");
    type(f->getLocation(), f->getReturnType(), assignment(f) && deleted);
    for (auto *p : f->parameters())
      type(p->getLocation(), p->getType(), special(p));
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
        if (ck.report(
                l, "LCPP004",
                "lcpp::move requires a real nonthrowing move constructor; copy fallback is forbidden"))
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
  bool TraverseDecl(Decl *d) {
    if (!d)
      return true;
    if (!isa<TranslationUnitDecl, NamespaceDecl, LinkageSpecDecl, ExportDecl>(d) &&
        !ck.business(d->getLocation()))
      return true;
    return RecursiveASTVisitor<Visitor>::TraverseDecl(d);
  }
  bool VisitFunctionDecl(FunctionDecl *f) {
    function(f);
    return true;
  }
  bool VisitVarDecl(VarDecl *v) {
    if (!v->isImplicit() && !isa<ParmVarDecl>(v)) {
      type(v->getLocation(), v->getType());
      if (v->hasGlobalStorage() && !v->isLocalVarDecl() && v->hasInit())
        OutsideFunction(ck).Visit(v->getInit());
    }
    return true;
  }
  bool VisitParmVarDecl(ParmVarDecl *p) {
    type(p->getLocation(), p->getType(), special(p));
    return true;
  }
  bool VisitFieldDecl(FieldDecl *d) {
    if (!d->isImplicit())
      type(d->getLocation(), d->getType());
    return true;
  }
  bool VisitTypedefNameDecl(TypedefNameDecl *d) {
    type(d->getLocation(), d->getUnderlyingType());
    return true;
  }
  bool VisitLambdaExpr(LambdaExpr *e) {
    if (!ck.business(e->getBeginLoc()))
      return true;
    bool ref = e->getCaptureDefault() == LCD_ByRef;
    for (auto &c : e->captures())
      ref |= c.getCaptureKind() == LCK_ByRef;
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
    if (ck.business(loc.getBeginLoc()) && denied(loc.getTypePtr()->getTemplateName().getAsTemplateDecl()))
      ck.report(loc.getBeginLoc(), "LCPP002", "forbidden ownership or synchronization template");
    return true;
  }
  bool VisitTagTypeLoc(TagTypeLoc loc) {
    if (ck.business(loc.getBeginLoc()) && denied(loc.getDecl()))
      ck.report(loc.getBeginLoc(), "LCPP002", "forbidden ownership or synchronization type");
    return true;
  }
  bool VisitExplicitCastExpr(ExplicitCastExpr *e) {
    if (ck.business(e->getExprLoc()) && e->getTypeAsWritten()->isReferenceType())
      ck.report(e->getExprLoc(), "LCPP006", "reference cast forbidden; use lcpp::move for consumption");
    return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr *e) {
    auto l = e->getExprLoc();
    if (!ck.business(l))
      return true;
    auto *c = e->getConstructor();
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
    if (!f || !f->getIdentifier())
      return true;
    if (ck.primitive(f) && !directMoves.count(e))
      ck.report(l, "LCPP006", "lcpp::move must be called directly; its address cannot escape");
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
    if (assignment(f))
      ck.report(l, "LCPP005",
                "object assignment forbidden; construct a new binding or use a named operation");
    if (forbidden(e->getType()))
      ck.report(l, "LCPP002", "forbidden synchronization or shared ownership result");
    if (ck.primitive(f)) {
      directMoves.insert(e->getCallee()->IgnoreParenImpCasts());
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
      d.Report(d.getCustomDiagID(DiagnosticsEngine::Error,
                                 "[LCPP000] invalid plugin arguments; supply roots and sdk directories"));
      return false;
    };
    for (auto &s : args) {
      auto [k, v] = llvm::StringRef(s).split('=');
      std::error_code ec;
      auto p = fs::canonical(v.str(), ec);
      if (ec || !fs::is_directory(p, ec))
        return invalid();
      if (k == "roots")
        scope.roots.push_back(p);
      else if (k == "trusted")
        scope.trusted.push_back(p);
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
