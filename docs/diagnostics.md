# Limited C++ diagnostics

Read the failing operation and the evidence notes together. Establish what must survive before editing the code. Rebuild with the same checked target and run its tests after each repair. Never narrow ROOTS or expand TRUSTED to silence a finding.

| Code | What happened | Safe next action |
|---|---|---|
| LCPP000 | Invalid scope, SDK or plugin configuration | Verify real source paths, plugin loading and the SDK location. |
| LCPP001 | Business code exposed a reference | Pass a value for an independent copy, a pointer for explicit indirection or a Lease for restricted access. |
| LCPP002 | Shared ownership or direct synchronization | Keep one Owner, distribute permissions and use FF for scheduling. |
| LCPP003 | Lambda captured by reference | Capture independent data by value. Transfer ownership only if the caller gives it up. |
| LCPP004 | A move can throw, selects copy or accepts cv rvalues | Inspect the selected overload. Prepare resources separately and implement a genuine nonthrowing move, or copy explicitly by passing a copyable value. |
| LCPP005 | Object assignment | Initialize a fresh binding, invoke a named mutation or reuse a slot. |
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
| LCPP-AUDIT | Optional external-call review | Verify retention and lifetime in the external contract. |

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
