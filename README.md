# Limited C++

**Everything is a value, including permission to access an object.**

Limited C++ is a Clang 19 frontend plugin and a small header-only SDK for C++ business code. It checks how values move, which bindings remain usable, and where borrowed addresses can escape. You keep ordinary C++ types, templates, algorithms, RAII, and the platform ABI.

The goal is to make a call site answer three questions. Who owns the object? What may the callee do with it? What can the caller still use?

```cpp
#include <limited_cpp/move.hpp>
#include <memory>

int read(std::unique_ptr<int> owner) { return *owner; }

int main() {
    auto x = std::make_unique<int>(42);
    int answer = read(lcpp::move(x));
    // Uncomment the next line to see LCPP101.
    // return *x;
    return answer != 42;
}
```

`lcpp::move(x)` permanently consumes the binding. Even assigning a fresh owner to `x` is an error. Give the new owner a new name, or use a reusable slot when the *storage* needs to survive successive values. Normal C++ destruction still runs.

**v0.3 · Experimental · Linux · Clang/LLVM 19.1.7 · MIT**

[Build](#build-and-run) · [CMake integration](#check-your-own-target) · [Contracts](docs/contracts.md) · [Diagnostics](docs/diagnostics.md) · [Agent guide](.agents/skills/limited-cpp/SKILL.md) · [Benchmarks](bench/README.md)

## Read the call site

| Expression | Contract |
| --- | --- |
| `f(x)` | A by-value parameter copies a copyable lvalue. The caller keeps `x`. |
| `f(lcpp::move(x))` | Hand off a whole mutable local or value parameter. All later uses of that binding are invalid. |
| `f(p)` | Copy a pointer. The target still needs a live owner. |
| `f(rw.borrow_ro())` | Pass read permission. Wait for outstanding readers to finish before writing through `rw`. |
| `f(lcpp::move(rw))` | Transfer the writer. The owner still controls the target's lifetime. |
| `lcpp::swap(a, b)` | Exchange two live values and their dependencies. Swapping pointers or Leases exchanges the handles. |
| `return std::exchange(slot, next)` | Extract the previous value. Use a named mutation when you only need to update the slot. |

Checked business interfaces pass values. Use explicit indirection when you need it. Keep `std::unique_ptr` for unique ownership, use named mutations for updates, and return locals naturally for copy elision. Write assignments as standalone updates and read the target in a separate statement. Ordinary scalar and pointer assignments remain available. Pure-data POD structs also support trivial assignment when all fields and bases recursively contain only arithmetic or enum data, including arrays.

The checker enforces these [business contracts](docs/contracts.md).

- Pass values or Leases. Raw reference interfaces, reference captures, perfect forwarding, class assignment, shared ownership and direct thread management are restricted. Moves must be nonthrowing, allocation-free and genuine.
- Keep pointers typed. Bind a raw `void*` only at an authorized allocation. The checker diagnoses slicing, traversal of derived arrays through base pointers and conflicting operand evaluation.
- Use static dispatch, templates and typed argument packs. Business code excludes virtual methods and bases, RTTI expressions, default function arguments, C-style varargs, raw unions, `mutable`, `const_cast` and global allocation overloads. Ordinary inheritance, `std::any` and `std::function` remain available.
- Use structured control flow and return errors as values. The plugin rejects `goto`, `throw` and `try` blocks in business code. External calls may still throw.
- Globals, static data members and function-local statics require top-level `const`. Thread-local variables follow separate escape rules. The [metrics example](examples/metrics) keeps counters inside a trusted implementation and tests the same business operation with counting enabled and disabled.

## Build and run

Use Linux, CMake 3.27+, Ninja, Python 3, and **matching Clang and LLVM 19.1.7**. The plugin builds as C++17. The primary test matrix runs business code in C++14 and C++20. The Debian 13 setup uses `clang-19`, `llvm-19-dev`, `libclang-cpp19`, and `libclang-19-dev`.

Build the plugin and standalone examples without any companion repositories.

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++-19
cmake --build build
ctest --test-dir build -E '^rules$' --output-on-failure
```

For Clang headers outside LLVM's include directory, pass `-DCLANG_HEADERS=/path/to/include` to CMake. That directory must contain `clang/Frontend`.

### See a diagnostic

This command should report **LCPP019** in `reset`, which discards the previous string. The same call in `take` is valid because the caller receives the previous value.

```sh
clang++-19 -std=c++14 @cmake/warnings.rsp -fsyntax-only -fplugin="$PWD/build/lcpp.so" \
  -Xclang -add-plugin -Xclang lcpp \
  -fplugin-arg-lcpp-sdk="$PWD/include" \
  -fplugin-arg-lcpp-roots="$PWD/tests" \
  tests/discarded_exchange.cpp
```

The [diagnostic guide](docs/diagnostics.md) pairs each code with a repair. Current builds load the C++ plugin directly.

### Run the full suite

Place [Lease](https://github.com/OtakuNathan/lease) in `../lease` and [Flux Foundry](https://github.com/OtakuNathan/flux_foundry) in `../flux_foundry`. For the optional state machine example, check out [Jacquard](https://github.com/OtakuNathan/jacquard) with `PointerAccess` in **`../smgen`**.

```sh
./verify.sh
./tests/verify_modes.sh
```

On Debian, `verify.sh` can download the matching Clang development package and extract missing headers under `build/sdk` without installing system packages. It builds the project and runs CTest. The [rule suite](tests/check.py) checks expected diagnostics and verifies plugin loading, scope configuration, macros, headers, and object generation. The second script runs optimized builds and ASan/UBSan builds of the examples.

## Check your own target

With the same compiler, add this repository as a source dependency. In this example the application's sources and headers live under `app/`.

```cmake
add_subdirectory(../limited_cpp limited_cpp-build)
add_executable(app app/main.cpp)
limited_cpp_enable(app ROOTS app AUDIT_UNKNOWN)
```

- Include all business source and header directories in `ROOTS`. The main source must be inside a checked root. The plugin resolves real paths and checks macros at their expansion sites.
- Keep `TRUSTED` for reviewed infrastructure. Headers outside the roots use ordinary C++ rules. Review directory boundaries alongside the code.
- `AUDIT_UNKNOWN` adds nonblocking remarks for unmodeled calls receiving tracked local borrows. It is optional.
- The [CMake helper](cmake/LimitedCpp.cmake) applies [the warning policy](cmake/warnings.rsp) to C++ sources of the selected target. All enabled warnings are errors. The policy explicitly enables checks for uninitialized reads, unused marked results, implicit fallthrough, variable-length arrays, suspicious parentheses, missing returns, conversions, dropped pointer qualifiers, and lifetime or sequencing mistakes. Updating the plugin triggers recompilation.

### Keep low-level operations explicit

| SDK | Example | Key distinction |
| --- | --- | --- |
| [Move](include/limited_cpp/move.hpp) | [Owners and algorithms](examples/demo.cpp) | Consuming a handle ends use of the binding. |
| [Swap](include/limited_cpp/swap.hpp) | [Checked exchange](examples/swap.cpp) | Both bindings survive the exchange. |
| [Defer](include/limited_cpp/defer.hpp) | [Scope cleanup](examples/defer.cpp) | A deferred callback must be nonthrowing. Its captures must remain valid until cleanup. |
| [Storage](include/limited_cpp/storage.hpp) | [Allocator domains](examples/storage/lifetime.cpp) | `destroy_at` ends an object lifetime. `deallocate` only returns clean storage. |
| [Unsafe casts](include/limited_cpp/unsafe.hpp) | [Interop](examples/interop/inspect.cpp) | An authorized cast still runs inside checked code. Debug builds log the site and reject misalignment. |

Grant `ALLOCATE`, `CONSTRUCT`, `DESTROY`, `DEALLOCATE`, and `UNSAFE_REINTERPRET` separately by directory. Before transferring release responsibility, query `lcpp::can_deallocate_from(dst, src)`. Compatibility is directional. v0.3 has no general relocation primitive. See [storage contracts](docs/contracts.md#storage-and-object-lifetime) and [checked reinterpretation](docs/contracts.md#checked-reinterpretation).

## Compose with other C++ libraries

The plugin works on its own. These companion libraries let a program describe access, execution, state transitions, and runtime boundaries separately.

| Library | What it describes | Where to start |
| --- | --- | --- |
| [Lease](https://github.com/OtakuNathan/lease) | Read and write permissions over an object with a stable owner | [Owner, writer, reader, and reusable slot](examples/lease_ff.cpp) |
| [Flux Foundry](https://github.com/OtakuNathan/flux_foundry) | A pipeline of operations, including asynchronous scheduling and aggregation | [Blueprint and request context](#keep-the-blueprint-stateless) |
| [Jacquard](https://github.com/OtakuNathan/jacquard) | Events, guards, transitions, and state machine models | [Review workflow using PointerAccess](examples/jacquard_lease_ff.cpp) |
| [Portal](https://github.com/OtakuNathan/portal) | Typed interfaces across runtimes | Keep runtime adapters at a reviewed boundary. Pass values or permissions into business code. |

### Keep the blueprint stateless

For a reusable Flux Foundry pipeline, prefer a `constexpr` blueprint with captureless nodes. Pass request-specific data explicitly. This synchronous example uses C++17 or later. For C++14, replace `static constexpr auto bp` with `static const auto bp`. Add the Flux Foundry checkout as a system include directory.

```cpp
#include <flow/flow.h>
namespace ff = flux_foundry;

struct Request { int amount; int total; };
using Context = ff::request_context<Request>;

static constexpr auto bp =
    ff::make_blueprint<Context*, ff::flow_async_agg_err_t>()
    | ff::transform([](Context* ctx) noexcept {
          ctx->payload().total += ctx->payload().amount;
          return ctx->payload().total;
      })
    | ff::end();

int main() {
    Context request(Request{2, 40});
    auto run = ff::make_fast_runner_view(bp);
    auto result = run(&request);
    return !result || request.payload().total != 42;
}
```

Each call can reuse the same blueprint with a fresh context. A context can also hold a move-only writer. Pass a narrower value or a read Lease to downstream stages that only observe results. The caller must keep the context and its dependencies alive. A stack address from this example cannot cross an asynchronous boundary.

Jacquard's `Machine<D, jacquard::PointerAccess>` passes `const D*` to guards, `D*` to transition and illegal-event handlers, and `const P*` for payloads. Keep those pointers inside the synchronous callback. Serialize access to each ordinary machine. Its reentry check provides no thread synchronization.

## What the checker can establish

The plugin inspects the Clang AST and follows control flow within a function. It tracks consumption across branches, some alias relationships, storage lifetimes, and known escape paths. For example, it can reject a pointer borrowed from a vector before a structural change and used afterward.

The owner remains responsible for stable storage, synchronization, and asynchronous lifetimes. Unknown callees, custom allocators, and indirect effects still need review. See [analysis boundaries](docs/contracts.md#analysis-boundaries) and the [developer guide for coding agents](.agents/skills/limited-cpp/SKILL.md).

## Performance evidence

In the [v0.3 measurements](bench/results/v0.3/summary.txt), a three-stage `unique_ptr` round trip took 1.146 times the reference baseline without LTO and 1.001 times with full LTO. The plugin checks source during compilation. Choices about value size, inlining, allocation, and the SDK's debug checks can still affect runtime cost.

See the [benchmark methods and raw results](bench/README.md) and the separate [container storage experiment](bench/storage/README.md).

## License

[MIT](LICENSE) © 2026 Nathan Wu
