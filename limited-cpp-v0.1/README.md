# Limited C++ v0.1 — executable AST gate prototype

A deliberately small, independent proof of concept for Nathan's constrained C++ business layer. No Pal repository change, no deployment. It uses **Clang 19's real AST via libclang** and Python bindings; CMake's compiler launcher gates each business compilation. This is not yet a Clang frontend shared-library plugin or a sound ownership checker. It works even when the real code generator is GCC.

## Reproduce

Linux, Python 3, Clang 19 shared library, CMake >= 3.27, Ninja, GCC or Clang. Install the matching LLVM runtime and Python package (Debian 13: libclang1-19); point to the actual library path on your system:

```sh
python3 -m venv .venv
. .venv/bin/activate
pip install -r requirements.txt
export LIBCLANG_FILE=/usr/lib/llvm-19/lib/libclang-19.so.1
python verify.py
```

Standalone: `python checker.py --root tests --launch -- g++ -std=c++14 -c tests/good.cpp -o /tmp/good.o`. `--launch` runs the real compiler only if the AST check succeeds. Parser failure or an unsupported source count/response file is a hard failure. The CMake helper sets target `CXX_COMPILER_LAUNCHER` and must be enabled for every business target. `--trusted` scopes are available in standalone mode, not automatically configured. Set roots to cover all business headers; trusted library code remains an explicit review boundary.

## Current rules

- LCPP001: rejects declared references for parameters, variables, fields, aliases and function return types, including canonical deduced/aliased types. Allows reference parameters of recognized language copy/move special members. Does not prohibit all implicit borrowed access (including `this` and return expressions), or fully analyze instantiated templates.
- LCPP002: blocks named std synchronization types and shared/weak pointers (including aliases, selected API references and nested type spellings); selected pthread and std synchronization function calls. This is an initial deny-list, not a transitive effect system.
- LCPP003: rejects top-level & in explicit lambda capture lists; conservative, not full semantic capture/escape analysis.
- LCPP004: declared move constructors must have a basic unconditional `noexcept`. A dependent/computed noexcept expression currently fails conservatively; this does not prove no allocation, no termination, presence of a move constructor, or destructive consumption.

Existing tests verify the positive target builds and runs, and each negative target fails with the expected diagnostic, rather than merely failing compilation for unrelated reasons.

## Next work (not implemented)

1. Replace Python/libclang launcher with a version-pinned C++ Clang frontend plugin (`PluginASTAction`, diagnostics as errors). Structural canonical AST/type identity, template instantiation traversal, exact macro expansion location policy. Launcher prototype may differ from actual GCC preprocessing; always treat parser failure as failure. Require a clean build and protected CI config; CMake alone can be changed or bypassed.
2. Define explicit copy/move/relocate/swap, ownership domain, single owner, trusted primitive factories; prohibit implicit ownership conversions and copies, and all unapproved pointers/escaping aliases. Core design: move consumes source, no allocation/no failure in same domain; relocate changes domain and may fail leaving source unchanged. Do not conflate ordinary C++ std::move (cast) and destructive move.
3. CFG/dataflow lattice tracks Alive / Moved / Borrowed / MaybeMoved along branch/loop paths. Prevent reads after consumption, movement or invalidation with live leases; define explicit reinitialization. Analyze lambda captures, stored values, implicit receiver capabilities and indirect calls. Reject unproven constructs. Trusted move bodies have separate effect constraints; `noexcept` alone cannot certify them.
4. Reuse STL internally under reviewed facades. Explicitly prohibit hand-managed lifecycle transitions only for components declaring a Jacquard state contract; arbitrary if/switch cannot be reliably classified as state machines. Enforce Portal and FF contract boundaries; avoid broad exemptions.
5. Pin compiler/config/checker hash and target inventory outside agent-modifiable code or enforce protected review. For every rule, add positive/negative fixtures, including macros, templates, branch joins and trusted-boundary abuse. Contract tests remain necessary for placeholder behavior and business correctness.
