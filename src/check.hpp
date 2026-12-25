#pragma once
#include <clang/AST/ASTContext.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExprCXX.h>
#include <clang/Basic/SourceManager.h>
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace limited {
using namespace clang;
namespace fs = std::filesystem;
struct Scope {
  std::vector<fs::path> roots, trusted, unsafeReinterpret;
  std::map<std::string, std::vector<fs::path>> lifetime;
  fs::path sdk;
  bool audit = false;
};
struct Check {
  ASTContext &ctx;
  const Scope &scope;
  std::set<std::pair<unsigned, std::string>> seen;
  std::map<unsigned, bool> files;
  bool business(SourceLocation);
  bool report(SourceLocation, llvm::StringRef code, std::string message);
  void note(SourceLocation, llvm::StringRef, SourceRange = {});
  void flow(FunctionDecl *);
  bool unsafeCast(const FunctionDecl *);
  bool primitive(const FunctionDecl *);
  bool deferGuard(QualType);
  bool exchange(const FunctionDecl *);
};
inline bool nonthrow(const FunctionDecl *f) {
  auto *p = f->getType()->getAs<FunctionProtoType>();
  return p && !isUnresolvedExceptionSpec(p->getExceptionSpecType()) &&
         p->getExceptionSpecType() != EST_DependentNoexcept && p->isNothrow();
}
inline std::string name(const NamedDecl *d) { return d ? d->getQualifiedNameAsString() : ""; }
inline bool stdName(const NamedDecl *d) {
  auto *dc = d->getDeclContext();
  while (dc->isInlineNamespace())
    dc = dc->getParent();
  return dc->isStdNamespace();
}
inline bool addressOfCall(const FunctionDecl *f) {
  if (!f || !f->getIdentifier())
    return false;
  return (f->getName() == "addressof" && stdName(f)) ||
         (f->getName() == "__builtin_addressof" && f->getBuiltinID());
}
} // namespace limited
