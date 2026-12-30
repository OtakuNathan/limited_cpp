#pragma once
#include "check.hpp"
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/StringSwitch.h>

namespace limited {
// POD alone permits raw addresses. Inspect the element type once per array
// and visit shared sub-records once, even for deeply nested aggregates.
inline bool dataFields(QualType type, ASTContext &ctx,
                       llvm::SmallPtrSetImpl<const CXXRecordDecl *> &seen) {
  type = ctx.getBaseElementType(type);
  if (type->isArithmeticType() || type->isEnumeralType())
    return true;
  auto *decl = type->getAsCXXRecordDecl();
  auto *r = decl ? decl->getDefinition() : nullptr;
  if (!r || !r->isStruct() || !type.isPODType(ctx))
    return false;
  if (!seen.insert(r).second)
    return true;
  for (const auto &base : r->bases())
    if (!dataFields(base.getType(), ctx, seen))
      return false;
  for (auto *field : r->fields())
    if (!dataFields(field->getType(), ctx, seen))
      return false;
  return true;
}

// Only compiler-generated memberwise assignment qualifies. A POD may still
// overload operator= for other argument types.
inline const CXXMethodDecl *trivialAssignment(const FunctionDecl *f) {
  auto *m = dyn_cast_or_null<CXXMethodDecl>(f);
  if (!m || m->getOverloadedOperator() != OO_Equal || !m->isDefaulted() || !m->isTrivial() ||
      !(m->isCopyAssignmentOperator() || m->isMoveAssignmentOperator()))
    return nullptr;
  return m;
}

inline bool podAssignment(const FunctionDecl *f) {
  auto *m = trivialAssignment(f);
  if (!m)
    return false;
  auto *r = m->getParent();
  llvm::SmallPtrSet<const CXXRecordDecl *, 8> seen;
  return r->isCompleteDefinition() && !r->isDependentType() &&
         dataFields(QualType(r->getTypeForDecl(), 0), m->getASTContext(), seen);
}

struct Assignment {
  const Expr *lhs, *rhs;
  BinaryOperatorKind kind;
  SourceLocation loc;
  explicit operator bool() const { return lhs != nullptr; }
};

// Clang represents even a trivial struct assignment as a call. Preserve
// built-in write, lifetime and sequencing checks for both call spellings.
inline Assignment assignmentAt(const Stmt *s) {
  if (auto *b = dyn_cast<BinaryOperator>(s); b && b->isAssignmentOp())
    return {b->getLHS(), b->getRHS(), b->getOpcode(), b->getOperatorLoc()};
  if (auto *c = dyn_cast<CallExpr>(s); c && trivialAssignment(c->getDirectCallee())) {
    if (auto *op = dyn_cast<CXXOperatorCallExpr>(c); op && op->getNumArgs() == 2)
      return {op->getArg(0), op->getArg(1), BO_Assign, op->getOperatorLoc()};
    if (auto *mc = dyn_cast<CXXMemberCallExpr>(c); mc && mc->getNumArgs() == 1) {
      // For p->operator=(x), track a write through p, never to p itself.
      const auto *lhs = mc->getImplicitObjectArgument();
      if (lhs->getType()->isPointerType())
        lhs = mc->getCallee()->IgnoreParenImpCasts();
      return {lhs, mc->getArg(0), BO_Assign, mc->getExprLoc()};
    }
  }
  return {};
}

inline bool isLeaseTemplate(QualType t, llvm::StringRef expected) {
  if (t.isNull())
    return false;
  t = t.getNonReferenceType().getCanonicalType();
  auto *d = t->getAsCXXRecordDecl();
  auto *spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(d);
  return spec && name(spec->getSpecializedTemplate()) == expected;
}

enum class Effect {
  IndependentValue,
  PreserveOrigin,
  BorrowBinding,
  BorrowStorage,
  Consume,
  Exchange,
  InvalidateStorage,
  Escape,
  Unknown
};

inline llvm::StringRef standardType(const CXXRecordDecl *d) {
  auto *spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(d);
  if (!spec || !stdName(spec->getSpecializedTemplate()))
    return {};
  return spec->getName();
}

inline Effect methodEffect(const CXXMethodDecl *m) {
  if (!m)
    return Effect::Unknown;
  auto t = standardType(m->getParent());
  if (t != "unique_ptr" && t != "vector" && t != "array" && t != "deque" && t != "basic_string")
    return Effect::Unknown;
  if (!m->getIdentifier()) {
    auto op = m->getOverloadedOperator();
    return op == OO_Subscript || op == OO_Star || op == OO_Arrow ? Effect::BorrowStorage
                                                                 : Effect::Unknown;
  }
  return llvm::StringSwitch<Effect>(m->getName())
      .Cases("data", "c_str", "get", "front", "back", "at", Effect::BorrowStorage)
      .Cases("begin", "cbegin", "end", "cend", "rbegin", "rend", "crbegin", "crend",
             Effect::BorrowStorage)
      .Cases("reset", "release", "clear", "reserve", "resize", "shrink_to_fit",
             Effect::InvalidateStorage)
      .Cases("insert", "erase", "assign", "append", "replace", "emplace", Effect::InvalidateStorage)
      .Cases("push_back", "emplace_back", "pop_back", "push_front", "emplace_front", "pop_front",
             Effect::InvalidateStorage)
      .Default(Effect::Unknown);
}

// A raw-pointer constructor or reset can install a new owner. A unique_ptr
// move, release(), and reset() without an argument have different contracts.
inline const Expr *adoptedPointer(const Stmt *s) {
  const Expr *p = nullptr;
  if (auto *init = dyn_cast<CXXConstructExpr>(s)) {
    if (init->getNumArgs() && standardType(init->getConstructor()->getParent()) == "unique_ptr")
      p = init->getArg(0);
  } else if (auto *c = dyn_cast<CXXMemberCallExpr>(s)) {
    auto *m = c->getMethodDecl();
    if (m && m->getIdentifier() && m->getName() == "reset" && c->getNumArgs() &&
        standardType(m->getParent()) == "unique_ptr")
      p = c->getArg(0);
  }
  return p && p->getType()->isPointerType() && !isa<CXXDefaultArgExpr>(p) ? p : nullptr;
}

inline const Expr *receiver(const CallExpr *c) {
  if (auto *mc = dyn_cast<CXXMemberCallExpr>(c))
    return mc->getImplicitObjectArgument();
  if (auto *op = dyn_cast<CXXOperatorCallExpr>(c); op && op->getNumArgs())
    return op->getArg(0);
  return nullptr;
}
inline QualType elementType(const CXXRecordDecl *record) {
  auto kind = standardType(record);
  if (kind != "vector" && kind != "deque" && kind != "list" && kind != "forward_list" && kind != "set" &&
      kind != "multiset" && kind != "unordered_set" && kind != "unordered_multiset")
    return {};
  return cast<ClassTemplateSpecializationDecl>(record)->getTemplateArgs()[0].getAsType();
}

inline const Expr *insertedValue(const CXXMemberCallExpr *call) {
  auto *m = call->getMethodDecl();
  if (!m || !m->getIdentifier() || elementType(m->getParent()).isNull())
    return nullptr;
  auto op = m->getName();
  unsigned n = call->getNumArgs();
  if (!n)
    return nullptr;
  if (op == "push_back" || op == "push_front" || op == "insert" || op == "insert_after" ||
      op == "assign" || (op == "resize" && n == 2) ||
      ((op == "emplace_back" || op == "emplace_front") && n == 1) ||
      ((op == "emplace_after" || op == "emplace_hint") && n == 2) ||
      (op == "emplace" && n == (standardType(m->getParent()).ends_with("set") ? 1u : 2u)))
    return call->getArg(n - 1);
  return nullptr;
}
inline bool isBasePointerCast(const CastExpr *cast) {
  if (!cast->getType()->isPointerType())
    return false;
  if (cast->getCastKind() == CK_DerivedToBase || cast->getCastKind() == CK_UncheckedDerivedToBase)
    return true;
  if (cast->getCastKind() != CK_BitCast)
    return false;
  auto from = cast->getSubExpr()->getType();
  if (!from->isPointerType())
    return false;
  auto *d = from->getPointeeType()->getAsCXXRecordDecl();
  auto *b = cast->getType()->getPointeeType()->getAsCXXRecordDecl();
  return b && d && d->hasDefinition() && d->isDerivedFrom(b);
}

} // namespace limited
