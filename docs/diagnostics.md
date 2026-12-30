# Limited C++ diagnostics

Read the failing operation and the evidence notes together. Establish what must survive before editing the code. Rebuild with the same checked target and run its tests after each repair. Never narrow ROOTS or expand TRUSTED to silence a finding.

| Code | What happened | Safe next action |
|---|---|---|
| LCPP000 | Invalid scope, SDK or plugin configuration | Verify real source paths, plugin loading and the SDK location. |
| LCPP001 | Business code exposed a reference | Pass a value for an independent copy, a pointer for explicit indirection or a Lease for restricted access. |
| LCPP002 | Shared ownership or direct synchronization | Keep one Owner, distribute permissions and use FF for scheduling. |
| LCPP003 | Lambda captured by reference | Capture independent data by value. Transfer ownership only if the caller gives it up. |
| LCPP004 | A move can throw, selects copy or accepts cv rvalues | Inspect the selected overload. Prepare resources separately and implement a genuine nonthrowing move, or copy explicitly by passing a copyable value. |
| LCPP005 | Assignment used as an expression, or an ineligible object assignment | Separate the update from the read. For objects outside the pure-data POD exception, initialize a fresh binding or use a named mutation. |
| LCPP006 | Cast, forwarding or an indirect transfer | Keep the original by copying, or explicitly consume it with the SDK. |
| LCPP007 | Throwing destruction or deferred callback, allocation or copy during move | Move preparation outside transfer. Verify real cleanup behavior before declaring noexcept. |
| LCPP008 | Unsupported or untracked exchange | Use direct SDK swap on whole mutable replaceable locals of the same type. Keep immobile objects in place. |
| LCPP009 | A single argument can construct a business type implicitly or a conversion operator is implicit | Declare it explicit. Write `query(UserId{42})` or use an explicit conversion. |
| -Werror=conversion | Clang diagnosed a numeric conversion | Match operand types and validate the range before narrowing. |
| `LCPP010` | Overloaded comma, logical AND/OR or unary address-of | Split statements, use built-in short-circuit guards or use a named accessor. Binary bitwise AND remains available. |
| `LCPP011` | A base value would discard derived state | Preserve the complete type, pass a pointer or Lease, or project named fields. |
| `LCPP012` | A base pointer would traverse derived storage | Index the derived range first. Convert only the individual element address for access. |
| `LCPP013` | Raw access to persistent state escapes, or a TLS Lease crosses a known escape boundary | Return a Lease or independent snapshot. Keep TLS permissions on their owning thread. |
| `LCPP014` | Unauthorized lifetime operation or manual cleanup outside the SDK | Prefer RAII. In authorized modules use `lcpp::destroy_at` and `lcpp::deallocate` with matching storage. |
| `LCPP015` | Invalid element, storage state or release address | Check the index and object lifetime. Destroy live elements once and return the original base and count to the matching allocator. |
| `LCPP016` | A unique_ptr constructor or reset adopts a known borrow | Keep the borrow or transfer the original owner via `lcpp::move`. Never adopt another owner's `get()` result. |
| `LCPP017` | Unchecked or unauthorized reinterpretation | Use a direct `lcpp::unsafe_reinterpret_cast<T*>(p)` inside a module with `UNSAFE_REINTERPRET`. Check alignment, lifetime and permitted access. |
| `LCPP018` | Missing or invalid allocator compatibility query | Implement `bool can_deallocate_from(Source) const noexcept` on the destination. Keep the source allocator if compatibility is unknown. |
| `LCPP019` | Discarded the previous value from `std::exchange` | Use the previous value. For replacement alone, initialize a new binding, use a named update, or assign a scalar directly. |
| `LCPP020` | Direct, computed, or assembly `goto` in business code | Use a loop, `break`, `continue`, or an early return. Use RAII or `lcpp::defer` for cleanup. |
| `LCPP021` | Stored, captured or reassigned a `void*` outside the allocation exception | Keep a typed pointer or Lease. Check through every pointer and array layer. Only a single `void*` may bind an authorized raw allocation. Class deallocation functions retain their required first parameter. |
| `LCPP022` | Mutable binding with static storage duration | Use top-level `const` or `constexpr`. Keep mutable state in a local Owner and pass a Lease. |
| `LCPP023` | Virtual methods, virtual dispatch, virtual bases or polymorphic bases | Use templates, a typed callback or composition. |
| `LCPP024` | `typeid` or `dynamic_cast` | Use type traits or an explicit tag with a checked alternative. |
| `LCPP025` | Explicit exception handling or propagation | Return a status or result value. Use RAII or `lcpp::defer` for cleanup. |
| `LCPP026` | Global allocation or deallocation overload | Use a scoped allocator or a class-specific allocation function. |
| `LCPP027` | `mutable` field or lambda | Use an explicit mutation on a non-const object or pass a writable Lease. |
| `LCPP028` | Default function argument in a business declaration | Pass every argument explicitly or supply a named overload. Template defaults are allowed. |
| `LCPP029` | C-style variadic declaration, function type or call | Use a typed parameter pack or type-checked formatting. |
| `LCPP030` | Raw union definition or unchecked member access | Use a tagged representation such as `std::variant` or a typed storage slot. |
| `LCPP031` | Explicit `const_cast` | Preserve qualifiers. Obtain mutable access from the Owner. |
| `-Werror=dangling-gsl` | Borrow from a temporary owner | Bind the owner to a local before borrowing. |
| LCPP101 | A binding or alias was used after transfer | Save independent input before transfer or use the destination. |
| LCPP102 | Some paths can reach a consumed binding | End those paths early or move the use into the live branch. |
| LCPP103 | Assignment attempted to revive a binding | Declare a fresh binding or use an explicit storage slot. |
| LCPP104 | Partial or nonlocal consumption | Extract a payload through a named operation or transfer a whole live local. |
| -Werror=unsequenced | Clang detected conflicting operations | Split the operations into separate statements in the intended order. |
| LCPP105 | Operands with unspecified order conflict on a value or its storage | Follow the note to the other access. Save a snapshot before a write, exchange, transfer or storage change. |
| LCPP106 | Unsupported CFG, exception or suspension behavior | Isolate consumption in a synchronous operation with nonthrowing control flow. |
| LCPP107 | A local dependency crosses a lifetime boundary | Transfer an independent value or an owning object. Keep synchronous borrows local. |
| LCPP108 | A Lease exposed protected storage or a temporary write guard | Read an independent field or pass the Lease itself. |
| LCPP109 | A storage borrow crossed a possible invalidation | Follow the acquisition and change notes. Check existence, then borrow again. |
| `LCPP-PTR` | Informational remark on built-in pointer reassignment with `=` | Verify the target lifetime and the previous owner's cleanup path. This remark does not fail the build. |
| LCPP-AUDIT | Optional external-call review | Verify retention and lifetime in the external contract. |

## Clang warnings

The [shared flags](../cmake/warnings.rsp) promote all enabled warnings to errors on checked C++ targets. Clang may report a more specific subgroup, such as `-Wvla-cxx-extension`.

| Warning | Repair |
| --- | --- |
| `-Wuninitialized`, `-Wsometimes-uninitialized` | Initialize the value on every path before reading it. |
| `-Wunused-result` | Handle a marked result. Keep a deferred cleanup guard alive for its intended scope. |
| `-Wimplicit-fallthrough` | End the case explicitly or mark deliberate fallthrough with `[[fallthrough]];` in C++17 and later. |
| `-Wcast-qual` | Keep the pointee qualifiers or obtain mutable access from the Owner. |
| `-Wvla` | Use a compile-time bound or a container for a runtime size. |
| `-Wparentheses` | Separate assignment from the condition or make the intended grouping explicit. |
| `-Wreturn-type` | Return the required value on every reachable path. |
| `-Wreturn-stack-address` | Return an independent value or transfer the owner. |

## Repair examples

| Rejected | Replacement and precondition |
|---|---|
| `send(lcpp::move(req), req.id)` | `int id = req.id; send(lcpp::move(req), id);` for an integer snapshot |
| `std::swap(a,b)` | `lcpp::swap(a,b)` for eligible independent locals with the SDK header |
| `(void)std::exchange(slot, next)` | `return std::exchange(slot, next)` when the caller needs the old value. For an update alone, use the slot's named operation. |
| `auto p = ro->items.data();` | `int x = ro->items[0];` for a nonempty sequence when only one integer is needed |
| `auto p = owner.get(); owner.reset(); read(*p);` | Read before reset if the old value is needed. After reset only access a new live resource. |
| `auto it = v.begin(); v.reserve(n); read(*it);` | Reserve first. Then check that v is nonempty and obtain a fresh iterator. |

An alias can survive a change to an intermediate pointer while still depending on the original target. Reassigning a stale live pointer to a new target is allowed. Reassigning a consumed pointer binding is rejected.
