---
name: limited-cpp
description: >-
  Guides writing, debugging, and verifying C++14/20 business and authorized
  low-level modules under the Limited C++ v0.3 (lcpp.so) Clang 19 plugin, its
  SDK headers (move, swap, defer, storage, unsafe), and companion libraries
  (lease, flux_foundry, jacquard, portal). Activate whenever authoring or
  modifying targets with limited_cpp_enable, fixing LCPP000-LCPP019 /
  LCPP101-LCPP109 / LCPP-AUDIT diagnostics, or composing code with lease,
  flux_foundry, jacquard PointerAccess, and portal.
---

# Limited C++ v0.3 Guide

**Principle: "万物皆值，权限亦然."** Checked code is standard C++14/20 gated by the Clang 19 `lcpp` frontend plugin (`AddBeforeMainAction`) plus `-Werror=conversion`, `-Werror=dangling-gsl`, `-Werror=unsequenced`, and `-Werror=return-stack-address`. Valid programs keep standard ABI, destructors, and zero Release runtime overhead. Never narrow `ROOTS`, widen `TRUSTED`, or grant unnecessary capabilities to silence a finding.

## 1. Breaking Standard C++ Muscle Memory

| Standard C++ Habit (Rejected) | Diagnostic | Limited C++ v0.3 Replacement |
|---|---|---|
| `const T&` / `T&` / `T&&` / `auto&` | `LCPP001` | Value copy, `lease::access::shared_access<T>`, `exclusive_access<T>`, or non-escaping `T*` |
| `std::shared_ptr` / `weak_ptr` | `LCPP002` | Single Owner (`unique_ptr` / `OwnerCell`) + `lease` |
| `std::mutex` / `cv` / `atomic` / `thread` / `pthread_*` | `LCPP002` | `flux_foundry` executors/flows + `jacquard/atomic_machine.hpp` + `lease::access::shared` |
| `[&]` / `[&x]` lambda capture | `LCPP003` | `[x]`, `[x = lcpp::move(x)]`, or sync-only `[p = &x]` |
| Throwing move / copy fallback / non-deleted `T(const T&&)` | `LCPP004` | Genuine `T(T&&) noexcept` (no alloc/copy inside); delete `T(const T&&) = delete` if declared |
| `a = b` on class types / custom `operator=` | `LCPP005` | Fresh binding, named mutation (`rw.assign(v)`), `lcpp::swap`, or `ff::inplace_t<T>` |
| Discarded `std::exchange(slot, next)`, including a cast to void | `LCPP019` | Use the previous value for extraction. For replacement alone use `assign`, `emplace`, a fresh binding, or ordinary scalar assignment. |
| `std::move(x)` / `std::forward` / ref cast | `LCPP006` | Direct `lcpp::move(x)` (3-arg `std::move(first, last, out)` is allowed) |
| Throwing dtor or `defer` callback; alloc/copy in move ctor | `LCPP007` | `~T() noexcept`, `noexcept` defer lambda; prepare resources before transfer |
| `std::swap(a, b)` / partial swap | `LCPP008` | `lcpp::swap(a, b)` on complete mutable locals of the same replaceable type |
| Implicit 1-arg ctor or implicit conversion operator | `LCPP009` | Mark `explicit` (including ctors with trailing defaults); explicit `operator bool()` works in `if` |
| Numeric narrowing / sign mismatch | `-Werror=conversion` | Match types and validate range before explicit cast |
| Overloading or calling `,`, `&&`, `\|\|`, unary `&` | `LCPP010` | Separate statements, built-in short-circuit guards, named accessors (binary `&` / `\|` allowed) |
| Copying/moving `Derived` into standalone `Base` value | `LCPP011` | Keep concrete type, pass `Base*` / Lease, or construct from named fields |
| `Base* p = derived_arr;` or `++base_ptr` from `Derived` | `LCPP012` | Index `derived_arr[i]` first, then convert `&derived_arr[i]` for single-object access |
| Returning `&global` / `&static` / `&tls`; sending TLS Lease async | `LCPP013` | Return independent value snapshot or Lease (keep TLS Lease on owning thread; `const` non-TLS ptr OK) |
| `delete` / `free` / `realloc` / `std::destroy_at` / unauthorized `new` | `LCPP014` | Prefer RAII; in capability-granted dirs use `<limited_cpp/storage.hpp>` |
| Adopting borrowed ptr into `unique_ptr(other.get())` / `reset(p)` | `LCPP016` | Transfer owner via `lcpp::move(owner)` or adopt only a genuine `release()` |
| Raw `reinterpret_cast` or C-style pointer bit cast | `LCPP017` | Direct `lcpp::unsafe_reinterpret_cast<T*>(p)` inside `UNSAFE_REINTERPRET` dir |

Exemptions in business types: first parameter of copy/move ctor, deleted assignment signatures (`T& operator=(const T&) = delete`), builtin scalar/pointer assignment (`n = 2; p = &n;`), and by-value range-for.

## 2. SDK Primitives (`include/limited_cpp/*.hpp`)

- **`<limited_cpp/move.hpp>` — `lcpp::move(x)`**: Permanently consumes a whole mutable local or value param (`LCPP101`–`LCPP104`). Return locals naturally (`return x;`) for NRVO. Split same-expression conflicts (`LCPP105`): save fields before moving/mutating.
- **`<limited_cpp/swap.hpp>` — `lcpp::swap(a, b)`**: Exchanges two complete mutable locals of the same replaceable type without `operator=` (no arrays or direct const/ref members). Dependencies move with the exchanged values (`LCPP008`).
- **`<limited_cpp/defer.hpp>` — `lcpp::defer(fn)` / `LCPP_DEFER(fn)`**: Move-only `noexcept` scope guard (`cancel()`, `lcpp::move`, `lcpp::swap`). Runs in reverse order at scope exit; automatic destruction counts as a use of tracked captures (cancel before consuming a dependency). Inline straight-line cleanup lambdas are modeled by the storage lifetime checker.
- **`<limited_cpp/storage.hpp>` — Authorized lifetime primitives**:
  - `lcpp::allocate(&pool, n)` (`ALLOCATE`), `lcpp::construct_at(slot, args...)` (`CONSTRUCT`), `lcpp::destroy_at(obj)` (`DESTROY`), `lcpp::deallocate(&pool, base, n)` (`DEALLOCATE`).
  - `LCPP015` tracks block base, constant element offsets, double-destroy, live-element dealloc, and count mismatches. Order `LCPP_DEFER` guards so `destroy_at` runs before `deallocate`.
  - Before deallocating through a different allocator handle, query `lcpp::can_deallocate_from(dst, src)` (`LCPP018` requires `bool can_deallocate_from(Source) const noexcept`).
- **`<limited_cpp/unsafe.hpp>` — `lcpp::unsafe_reinterpret_cast<To>(from)`**: Requires directory grant `UNSAFE_REINTERPRET` (`LCPP017`). Pointer/integer addresses only (no references). In Debug (`!NDEBUG`), logs `[LCPP-REINTERPRET]` to stderr and aborts on misalignment; in Release (`NDEBUG`), compiles down to the cast alone.

## 3. Borrowing, Storage Invalidation & Escape (`LCPP107`–`LCPP109`)

Pointers remain usable for synchronous local work (`[p = &n]{ return *p; }`, `ScoreReceiver{&score, &ok}`, `p = &x`, `std::unique_ptr`), subject to three rules:

- **No local/TLS escape (`LCPP107` / `LCPP013`)**: Local addresses, array decay, local `lease` handles, container borrows (`data()`, `c_str()`, `get()`, `begin()`), and closures/containers holding them must not escape via `return`, outer scopes/slots, globals/statics/members, `*out`, or async/annotated boundaries (`ff::via`, `ff::await`, `ff::await_when_all/any`, FF executor `dispatch`, `[[clang::annotate("lcpp.escape")]]`).
- **No raw pointer extraction from Lease (`LCPP108`)**: Never store `write_arrow`, call `.operator->()` explicitly, take `&ro->x` / `&la::access(rw)->x` / `std::addressof`, or decay/borrow internal arrays out of a Lease. Read values inline or pass the Lease itself.
- **Reacquire internal storage borrows after mutation (`LCPP109`)**: For `unique_ptr`, `vector`, `deque`, `array`, and `basic_string`, after `reset`, `release`, `reserve`, `resize`, `clear`, `shrink_to_fit`, `push_*`/`pop_*`, `insert`, `erase`, `emplace*`, `assign`, `append`, `replace`, or non-self `lcpp::swap`, obtain a fresh `data()`/`get()`/`begin()` before use.
- **Consumed-alias invalidation (`LCPP101`/`LCPP102`)**: Consuming `x` invalidates local pointers, closures, and local leases derived from `x`. Reassigning a live stale pointer to a new live target (`p = &y;`) refreshes it; reassigning a consumed pointer binding (`LCPP103`) is forbidden.

## 4. Composing with the Four-Piece Set

- **`lease`**: Use `la::make_rw(obj)`, `la::make_ro(obj)`, `rw.borrow_ro()`, `la::access(rw)->...`, `la::value(ro)`, and `rw.assign(v)`. `rw.downgrade()` and `la::enable_shared(rw)` consume `rw` (`LCPP101` if reused). Avoid `rw.write(lambda)` / `ro.read(lambda)` and `rw = v` in business code.
- **`flux_foundry` (FF)**: Take `ff::result_t<T, E>` **by value** in `ff::then`, `ff::on_error`, and `receiver::emplace(value_type r)`. Extract move-only payloads via `auto x = lcpp::move(in).value();`. Mark step lambdas `noexcept`, prefer `-fno-exceptions -DFLUX_FOUNDRY_NO_EXCEPTION_STRICT=1`, include FF with `-isystem` (or CMake `SYSTEM PRIVATE`), and use `ff::inplace_t<T>` (`emplace`/`steal`) for reusable slots. Never pass local-origin pointers/closures across `via`/`await`.
- For **Jacquard**, define `SM_DEF`, include `<jacquard/machine.hpp>`, and inherit the generated `Machine<Derived, jacquard::PointerAccess>`.
  - Guards receive `GuardArg` (`const Derived*`). Transition and illegal-event hooks receive `TransArg` (`Derived*`). Guards and transitions may also receive `PayloadArg<P>` (`const P*`).
  - Use `self->field` and `payload->field`. Keep these borrowed pointers within the synchronous callback. Jacquard creates no Lease roots and cannot detect escaped pointers.
  - Serialize access to each ordinary machine. Its reentry check provides no thread synchronization. Keep ownership with the caller and dispatch events through the value or an existing writer.
  - Add `static_assert(Derived::validate_rulebook(), "incomplete rulebook");` after the class definition.
  - Use `jacquard/atomic_machine.hpp` for single-word lock-free state instead of `std::atomic`.
- **`portal`**: Keep FFI/RPC glue (`module.cpp`, `const std::string&`, `std::shared_ptr<Transport>`, exceptions) in a `TRUSTED` directory or separate boundary TU; expose a narrow value/lease API into checked business TUs.

## 5. CMake Capabilities & Verification

Grant minimal per-directory permissions only where needed:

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

Verify every change across both Release and Debug+ASan+UBSan (Debug activates `lease` orphan-reader/lineage checks, `FF` runner-reuse asserts, and `[LCPP-REINTERPRET]` alignment aborts):

```sh
./verify.sh                # build plugin + CTest (examples, interop, lifetime, 820+ rules)
./tests/verify_modes.sh    # C++14/20 x Debug(ASan+UBSan)/Release across all examples + storage
```

For full contract details and repair patterns, see [docs/contracts.md](../../../docs/contracts.md) and [docs/diagnostics.md](../../../docs/diagnostics.md). Reference examples: `examples/demo.cpp`, `examples/lease_ff.cpp`, `examples/jacquard_lease_ff.cpp`, `examples/swap.cpp`, `examples/defer.cpp`, `examples/storage/lifetime.cpp`, `examples/interop/inspect.cpp`.
