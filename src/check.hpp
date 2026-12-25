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
  std::vector<fs::path> roots, trusted;
  fs::path sdk;
};
struct Check {
  ASTContext &ctx;
  const Scope &scope;
  std::set<std::pair<unsigned, std::string>> seen;
  std::map<unsigned, bool> files;
  bool business(SourceLocation);
  bool report(SourceLocation, llvm::StringRef code, std::string message);
  void note(SourceLocation, llvm::StringRef);
  void flow(FunctionDecl *);
  bool primitive(const FunctionDecl *);
};
inline bool nonthrow(const FunctionDecl *f) {
  auto *p = f->getType()->getAs<FunctionProtoType>();
  return p && !isUnresolvedExceptionSpec(p->getExceptionSpecType()) &&
         p->getExceptionSpecType() != EST_DependentNoexcept && p->isNothrow();
}
inline std::string name(const NamedDecl *d) { return d ? d->getQualifiedNameAsString() : ""; }
} // namespace limited
