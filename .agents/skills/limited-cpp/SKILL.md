---
name: limited-cpp
description: >-
  Write and debug C++14/20 applications checked by Limited C++ v0.3.
  Use for targets using limited_cpp_enable or lcpp.so, SDK and Lease usage
  in those targets, and fixes for LCPP diagnostics. These rules apply to
  checked application code, including authorized low-level modules.
---

# Limited C++ v0.3 Guide

**Everything is a value, including permission to access an object.** Limited C++ checks business code using a Clang 19 frontend plugin and [a shared warning policy](../../../cmake/warnings.rsp). All enabled warnings are errors on checked C++ targets. For direct Clang invocations from the repository root, pass `@cmake/warnings.rsp`. The plugin preserves the C++ ABI. SDK checks and changes to data flow can affect performance. Never narrow `ROOTS`, widen `TRUSTED`, or grant unnecessary capabilities to silence a finding.

## 1. Choose the interface before writing the body

1. Identify the Owner and how long its address stays stable. Pass `x` to copy a copyable value. Pass `lcpp::move(x)` only when every reachable path is done with the binding. Return a local naturally with `return x;`.
2. For access to existing state, pass a read or write Lease by value. Write access permits mutation of the payload. Lifetime operations remain with the Owner. Use a typed pointer for explicit indirection with a known lifetime.
3. Read the target's `limited_cpp_enable` call. Check its roots, grants and language standard before choosing an SDK operation. Keep defaults in overloads or explicit configuration values.
4. On a diagnostic, read the accompanying source notes. Trace the original binding, the operation that changed it and the later use. Fix the earliest incorrect assumption and rebuild the checked target. See [diagnostic examples](../../../docs/diagnostics.md#repair-examples).

### Choose how to bind an implementation

**Keep dynamic dispatch at the boundaries that require it. Prefer static composition inside each boundary.**

Require only the operations the consumer uses. An implementation can satisfy the contract without inheriting from an interface or knowing its name.

- **Internal extension — concepts + static composition.** When the concrete type is known at compile time, compose it directly. For interchangeable implementations, express the contract with a C++20 concept or C++14 detection traits.
- **Runtime assembly — contract checks + type erasure.** When the consumer must handle an open set of implementations through one type, check each concrete type before erasing it. Keep a typed class API. Bind the instance and its matching operation table together at construction. For a dynamically loaded module, validate the ABI before binding and keep its code loaded through the last callback and destruction.

For example, select a parser plugin at runtime. If the plugin knows its token sink at compile time, instantiate `Scanner<Sink>` inside the plugin. Each token can then go directly to the sink without another runtime dispatch.

Erase only what varies. An incomplete type with a known destruction policy may need just an out-of-line destructor. Signature checks cover the shape of a contract. Verify behavior, failure semantics and lifetime separately.

### Restore type information at trusted boundaries

**Use `TRUSTED` to implement type-safe abstractions. Every interface back into checked code must restore the type information the foreign ABI erased.**

Prefer distinct native types when available. Keep unavoidable `void*` storage private to the adapter. Give each resource its own type so a `LibraryHandle` cannot be passed as a `MappingHandle`. Expose borrowed access through a typed view or Lease and ownership through a move-only RAII owner with the matching release operation. Apply the same rule to callback payloads and results.

### Quick repairs

| Standard C++ Habit (Rejected) | Diagnostic | Limited C++ v0.3 Replacement |
|---|---|---|
| `const T&` / `T&` / `T&&` / `auto&` | `LCPP001` | Value copy, `lease::access::shared_access<T>`, `exclusive_access<T>`, or non-escaping `T*` |
| `std::shared_ptr` / `weak_ptr` | `LCPP002` | Single Owner (`unique_ptr` / `OwnerCell`) + `lease` |
| `std::mutex` / `cv` / `atomic` / `thread` / `pthread_*` | `LCPP002` | `flux_foundry` executors/flows + `jacquard/atomic_machine.hpp` + `lease::access::shared` |
| `[&]` / `[&x]` lambda capture | `LCPP003` | `[x]`, `[x = lcpp::move(x)]`, or sync-only `[p = &x]` |
| Throwing move / copy fallback / non-deleted `T(const T&&)` | `LCPP004` | Genuine `T(T&&) noexcept` (no alloc/copy inside); delete `T(const T&&) = delete` if declared |
| Assignment result used in a condition, argument, chain or address expression | `LCPP005` | Write `a = b;` separately and read `a` on the next line. Keep the target live through the write. `a = lcpp::move(a);` consumes the target and fails LCPP103. |
| Object assignment outside pure-data POD structs / custom `operator=` | `LCPP005` | Fresh binding, named mutation (`rw.assign(v)`), `lcpp::swap`, or `ff::inplace_t<T>` |
| `std::move(x)` / `std::forward` / ref cast | `LCPP006` | Direct `lcpp::move(x)` (3-arg `std::move(first, last, out)` is allowed) |
| Throwing dtor or `defer` callback; alloc/copy in move ctor | `LCPP007` | `~T() noexcept`, `noexcept` defer lambda; prepare resources before transfer |
| `std::swap(a, b)` / partial swap | `LCPP008` | `lcpp::swap(a, b)` on complete mutable locals of the same replaceable type |
| Implicit 1-arg ctor or implicit conversion operator | `LCPP009` | Mark `explicit` and remove trailing default arguments; explicit `operator bool()` works in `if` |
| Numeric narrowing / sign mismatch | `-Werror=conversion` | Match types and validate range before explicit cast |
| Overloading or calling `,`, `&&`, `\|\|`, unary `&` | `LCPP010` | Separate statements, built-in short-circuit guards, named accessors (binary `&` / `\|` allowed) |
| Copying/moving `Derived` into standalone `Base` value | `LCPP011` | Keep concrete type, pass `Base*` / Lease, or construct from named fields |
| `Base* p = derived_arr;` or `++base_ptr` from `Derived` | `LCPP012` | Index `derived_arr[i]` first, then convert `&derived_arr[i]` for single-object access |
| Returning `&global` / `&static` / `&tls`; sending TLS Lease async | `LCPP013` | Return independent value snapshot or Lease (keep TLS Lease on owning thread; `const` non-TLS ptr OK) |
| `delete` / `free` / `realloc` / `std::destroy_at` / unauthorized `new` | `LCPP014` | Prefer RAII; in capability-granted dirs use `<limited_cpp/storage.hpp>` |
| Invalid element, release address or count | `LCPP015` | Destroy live elements once. Preserve the original allocation base and count for release. |
| Adopting borrowed ptr into `unique_ptr(other.get())` / `reset(p)` | `LCPP016` | Transfer owner via `lcpp::move(owner)` or adopt only a genuine `release()` |
| Raw `reinterpret_cast` or C-style pointer bit cast | `LCPP017` | Direct `lcpp::unsafe_reinterpret_cast<T*>(p)` inside `UNSAFE_REINTERPRET` dir |
| Missing allocator compatibility query | `LCPP018` | Use the original allocator or implement the directional query described below. |
| Discarded `std::exchange(slot, next)`, including a cast to void | `LCPP019` | Use the previous value for extraction. For replacement alone use `assign`, `emplace`, a fresh binding, or ordinary scalar assignment. |
| `goto`, `goto *target`, or `asm goto` | `LCPP020` | Use structured loops and early returns. Move shared cleanup into RAII or `lcpp::defer`. |
| `void*` variable, parameter, field, capture or reassignment | `LCPP021` | Keep a `T*` or Lease. Check through every pointer and array layer. Only a single `void*` may bind an authorized raw allocation. Class deallocation functions retain their required first parameter. Transient conversions remain legal. |
| Mutable global, static data member or function-local static | `LCPP022` | Use top-level `const` or `constexpr`. A const owner may still have a mutable payload. Keep mutable state in the execution context and pass a Lease. TLS follows LCPP013. |
| Virtual methods, virtual dispatch, virtual bases or polymorphic bases | `LCPP023` | Prefer static composition. For runtime selection, consider a typed callback or [contract-checked type erasure](#choose-how-to-bind-an-implementation). |
| `typeid` or `dynamic_cast` | `LCPP024` | Use type traits or an explicit tag with a checked alternative. |
| Explicit exception handling or propagation | `LCPP025` | Return a status or result value. Use RAII or `lcpp::defer` for cleanup. |
| Global allocation or deallocation overload | `LCPP026` | Use a scoped allocator or a class-specific allocation function. |
| `mutable` field or lambda | `LCPP027` | Use an explicit mutation on a non-const object or pass a writable Lease. |
| Default function argument in a business declaration | `LCPP028` | Pass every argument explicitly or supply a named overload. Template defaults are allowed. |
| C-style variadic declaration, function type or call | `LCPP029` | Use a typed parameter pack or type-checked formatting. |
| Raw union definition or unchecked member access | `LCPP030` | Use a tagged representation such as `std::variant` or a typed storage slot. |
| Explicit `const_cast` | `LCPP031` | Preserve qualifiers. Obtain mutable access from the Owner. |

The first source parameter of a copy or move constructor and deleted assignment signatures may use references. Built-in assignment to live scalar and typed pointer bindings remains available. Pure-data POD structs may use trivial defaulted copy or move assignment. Check bases, nested structs and array elements recursively for each concrete template specialization. Only arithmetic and enum leaves qualify. Any pointer or member pointer excludes the whole struct. Use by-value range loops. Ordinary inheritance, typed parameter packs, `std::function` and `std::any` remain available. Check external error behavior separately. LCPP025 does not prove that a library call cannot throw.

Treat `LCPP-PTR` on pointer reassignment as an informational review prompt. Check the new target's lifetime and the cleanup path for the previous resource. A pointer copy alone transfers no ownership. Keep valid assignments such as linked-list updates. The remark does not count as a warning under `-Werror`.

For instrumentation, follow the [checked metrics example](../../../examples/metrics/process.cpp). Expose a `void`, `noexcept` observation hook. Keep aggregation and counter reads in the [trusted runner](../../../examples/metrics/trusted/main.cpp). Test that enabling and disabling counting produces identical business results. A top-level `const` owner does not synchronize writes to the payload.

## 2. SDK Primitives (`include/limited_cpp/*.hpp`)

- **`<limited_cpp/move.hpp>` — `lcpp::move(x)`**: Permanently consumes a whole mutable local or value param (`LCPP101`–`LCPP104`). Return locals naturally (`return x;`) for NRVO. Save fields before moving or mutating to avoid evaluation order conflicts (`LCPP105`). For unsupported control flow (`LCPP106`), isolate the transfer in a synchronous nonthrowing function.
- **`<limited_cpp/swap.hpp>` — `lcpp::swap(a, b)`**: Exchanges two complete mutable locals of the same replaceable type without `operator=` (no arrays or direct const/ref members). Dependencies move with the exchanged values (`LCPP008`).
- **`<limited_cpp/defer.hpp>` — `lcpp::defer(fn)` / `LCPP_DEFER(fn)`**: Move-only `noexcept` scope guard (`cancel()`, `lcpp::move`, `lcpp::swap`). Runs in reverse order at scope exit; automatic destruction counts as a use of tracked captures (cancel before consuming a dependency). Inline straight-line cleanup lambdas are modeled by the storage lifetime checker.
- **`<limited_cpp/storage.hpp>` — Authorized lifetime primitives**:
  - `lcpp::allocate(&pool, n)` (`ALLOCATE`), `lcpp::construct_at(slot, args...)` (`CONSTRUCT`), `lcpp::destroy_at(obj)` (`DESTROY`), `lcpp::deallocate(&pool, base, n)` (`DEALLOCATE`).
  - `LCPP015` tracks block base, constant element offsets, double-destroy, live-element dealloc, and count mismatches. Order `LCPP_DEFER` guards so `destroy_at` runs before `deallocate`.
  - Before deallocating through a different allocator handle, query `lcpp::can_deallocate_from(dst, src)` (`LCPP018` requires `bool can_deallocate_from(Source) const noexcept`).
- **`<limited_cpp/unsafe.hpp>` — `lcpp::unsafe_reinterpret_cast<To>(from)`**: Requires directory grant `UNSAFE_REINTERPRET` (`LCPP017`). Pointer/integer addresses only (no references). In Debug (`!NDEBUG`), logs `[LCPP-REINTERPRET]` to stderr and aborts on misalignment; in Release (`NDEBUG`), compiles down to the cast alone.

## 3. Borrowing, Storage Invalidation & Escape (`LCPP107`–`LCPP109`)

Pointers remain usable for synchronous local work (`[p = &n]{ return *p; }`, `ScoreReceiver{&score, &ok}`, `p = &x`, `std::unique_ptr`), subject to these rules.

- **No local/TLS escape (`LCPP107` / `LCPP013`)**: Local addresses, array decay, local `lease` handles, container borrows (`data()`, `c_str()`, `get()`, `begin()`), and closures/containers holding them must not escape via `return`, outer scopes/slots, globals/statics/members, `*out`, or async/annotated boundaries (`ff::via`, `ff::await`, `ff::await_when_all/any`, FF executor `dispatch`, `[[clang::annotate("lcpp.escape")]]`).
- **No raw pointer extraction from Lease (`LCPP108`)**: Never store `write_arrow`, call `.operator->()` explicitly, take `&ro->x` / `&la::access(rw)->x` / `std::addressof`, or decay/borrow internal arrays out of a Lease. Read values inline or pass the Lease itself.
- **Reacquire internal storage borrows after mutation (`LCPP109`)**: For `unique_ptr`, `vector`, `deque`, `array`, and `basic_string`, after `reset`, `release`, `reserve`, `resize`, `clear`, `shrink_to_fit`, `push_*`/`pop_*`, `insert`, `erase`, `emplace*`, `assign`, `append`, `replace`, or non-self `lcpp::swap`, obtain a fresh `data()`/`get()`/`begin()` before use.
- **Consumed-alias invalidation (`LCPP101`/`LCPP102`)**: Consuming `x` invalidates local pointers, closures, and local leases derived from `x`. Reassigning a live stale pointer to a new live target (`p = &y;`) refreshes it; reassigning a consumed pointer binding (`LCPP103`) is forbidden.

## 4. Working with companion libraries

- With **Lease**, keep the owner stable. Create a root with `la::make_rw(obj)` or `la::make_ro(obj)` only when no other root exists for that object. Derive readers from an existing writer using `rw.borrow_ro()`.
  - Use `la::access(x)->field` for in-place access. `la::value(ro)` clones a Lease payload, while `la::value(ptr)` copies the pointer.
  - Use `rw.assign(v)` for a named update. `rw.downgrade()` and `la::enable_shared(rw)` consume the writer binding. Avoid `rw.write(lambda)`, `ro.read(lambda)`, and `rw = v` in business code.
- With **Flux Foundry (FF)**, prefer captureless nodes and a reusable `static constexpr` blueprint when the types allow it. For the [request context example](../../../README.md#keep-the-blueprint-stateless), use `static const` in C++14.
  - Pass invocation state through explicit input such as a `ff::request_context<Session>*`. A session can own a single writer. Pass a snapshot or a read Lease to stages that only observe data. Keep stack contexts within synchronous execution. Never pass local pointers or closures that borrow locals across `via` or `await`.
  - Take `ff::result_t<T, E>` by value in `ff::then` and `receiver::emplace(value_type r)`. Extract move-only payloads with `auto x = lcpp::move(in).value();`. Keep reusable storage in `ff::inplace_t<T>` with `emplace` and `steal`.
  - Mark step lambdas `noexcept`, prefer `-fno-exceptions -DFLUX_FOUNDRY_NO_EXCEPTION_STRICT=1`, and include FF with `-isystem` or CMake `SYSTEM PRIVATE`.
- For **Jacquard**, define `SM_DEF`, include `<jacquard/machine.hpp>`, and inherit the generated `Machine<Derived, jacquard::PointerAccess>`.
  - Guards receive `GuardArg` (`const Derived*`). Transition and illegal-event hooks receive `TransArg` (`Derived*`). Guards and transitions may also receive `PayloadArg<P>` (`const P*`).
  - Use `self->field` and `payload->field`. Keep these borrowed pointers within the synchronous callback. Jacquard creates no Lease roots and cannot detect escaped pointers.
  - Serialize access to each ordinary machine. Its reentry check provides no thread synchronization. Keep ownership with the caller and dispatch events through the value or an existing writer.
  - Add `static_assert(Derived::validate_rulebook(), "incomplete rulebook");` after the class definition.
  - Use `jacquard/atomic_machine.hpp` for single-word lock-free state instead of `std::atomic`.
- With **Portal**, isolate FFI and RPC adapters in a reviewed `TRUSTED` directory or separate translation unit. Expose a small API of values and Leases to checked code.

## 5. CMake Capabilities & Verification

Grant only the permissions each directory needs. The following integration example assumes the target and plugin already exist.

```cmake
limited_cpp_enable(app
  ROOTS src
  TRUSTED src/detail/runtime
  ALLOCATE src/storage
  CONSTRUCT src/storage
  DESTROY src/storage
  DEALLOCATE src/storage
  UNSAFE_REINTERPRET src/interop
  AUDIT_UNKNOWN) # optional nonblocking LCPP-AUDIT remarks on unknown external calls
```

For an application using Limited C++, rebuild the affected target with its existing CMake configuration and run its tests. Check Debug and Release for changes involving ownership, instrumentation or unsafe casts. Use the application's configured sanitizers when available. For `LCPP000`, verify the main source belongs to a checked root and the plugin and SDK paths match the build.

For the Limited C++ repository itself, see the [full suite prerequisites](../../../README.md#run-the-full-suite) and run these commands from the repository root.

```sh
./verify.sh                # Plugin, examples, metrics on/off and diagnostic regressions
./tests/verify_modes.sh    # C++14/20 in Debug (ASan + UBSan) and Release
```

See the [contracts](../../../docs/contracts.md) and [diagnostics](../../../docs/diagnostics.md) for detailed limits. The [examples](../../../examples) cover values, Lease, FF, Jacquard, swap, deferred cleanup, storage and interop.
