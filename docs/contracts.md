# Limited C++ v0.3 business contracts

At each call, identify the value being passed, the storage it depends on, and the operation that ends that dependency. Passing a pointer or a Lease copies or moves a handle. The owner must keep the target alive at a stable address for the entire access.

## Values and operations

| Expression | Effect on the caller |
|---|---|
| `f(x)` with a value parameter | Copy a copyable value. Keep x. A copied pointer still points at the same object. |
| `f(T{})` | Supply a fresh value. |
| `lcpp::move(x)` | Consume x permanently, even for a scalar or pointer, an ignored result or a library call taking a const reference. |
| `return x` | Return the local naturally and allow copy elision. |
| `lcpp::swap(a,b)` | Exchange values and the dependencies they carry. Both bindings remain live. |
| `auto old = std::exchange(slot, next)` | Extract the old value and leave the replacement in the slot. A discarded result triggers LCPP019. |
| `la::access(x)` | Address a value, pass a pointer through unchanged, or use an existing Lease. |
| `la::value(cap)` | Clone the payload. Independent data can outlive the original. Pointer-bearing copies can retain dependencies. |
| `rw.borrow_ro()` | Keep the writer. Lease enforces reader and writer restrictions. |
| `rw.downgrade()`, `la::enable_shared(rw)` | Consume the writer binding. |
| `box.steal()` | Extract the payload of a nonempty FF slot. The slot stays reusable. |
| `owner.get()`, `v.data()`, `v.begin()` | Borrow internal storage. Reacquire after a structural change. |

Use by-value business signatures, explicit value captures and named operations. Built-in assignments to live scalar and pointer bindings are legal. Class assignment, raw reference interfaces, forwarding, shared ownership and direct synchronization are restricted. Copy and move constructors may use the first source reference. Deleted assignment signatures are allowed. A cv-qualified rvalue constructor must be deleted if declared. The plugin never injects declarations or changes overload resolution.

### Assignment is a standalone update

LCPP005 requires an evaluated assignment to stand alone. This includes scalar and pointer assignment, compound assignment and explicit calls to `operator=`. Write the update first and read the target afterward. A standalone update in a loop header is fine. Unevaluated contract queries such as `noexcept(a = b)` remain available.

```cpp
a = b;                    // Copy the value and keep b live.
use(a);                   // Read the updated value.
a = lcpp::move(b);        // Consume b, even for pure data.
// a = lcpp::move(a);     // LCPP103. The target must still be live at the write.
// use(a = c);            // LCPP005
// auto p = &(a = c);     // LCPP005
// a = c = d;             // LCPP005
```

For a defaulted assignment in a class template, the checker defers the eligibility decision until the specialization is known. For example, a `Box` struct template with a single `T` field can support assignment for `Box<int>` while rejecting it for `Box<int*>`.

LCPP005 also accepts implicit or explicitly defaulted trivial copy and move assignment of pure-data POD structs, including the required reference signatures. Every base and non-static field must recursively be a POD struct, arithmetic type, enum or array of eligible elements. A single pointer, function pointer or member pointer anywhere in that storage disqualifies the entire struct. Classes declared with `class`, unions and custom assignment operators remain excluded. The check cannot distinguish an integer handle from ordinary numeric data. Consumed-binding and slicing checks still apply.

## Typed pointer bindings

Built-in pointer reassignment with `=` emits an informational `LCPP-PTR` remark at the assignment site. Check that the new target stays alive and that overwriting the address preserves a way to release any resource you own. Copying an address does not transfer ownership. Pointer initialization, pointer arithmetic and writes to non-pointer payloads remain quiet. The remark is independent of AUDIT_UNKNOWN and remains nonblocking under `-Werror`. Existing lifetime and escape errors still apply.

LCPP021 checks the resolved type of variables, parameters, fields, array elements and lambda captures, including aliases, `auto` and cv-qualified forms of `void*`. The checker follows pointer and array layers to the underlying type. It rejects `void**`, `const void***` and `void *(*slots)[4]`. It stops at function types, so `void (*callback)()` and pointers to that callback remain valid. Typed indirection such as `Data**` is allowed.

Keep a `T*` when you know the element type. Use a Lease when the interface needs to express access permission.

An automatic local may bind the direct `void*` result of an allocation recognized by the lifetime checker, such as `std::malloc`, allocating `::operator new` or `lcpp::allocate` with a raw allocator. The call still requires ALLOCATE. This exception applies only to a single pointer layer. Taking the address of that local and storing it in `auto slot = &p;` creates a forbidden `void**` binding. Do not copy the binding into another `void*`, capture it or reassign it. A typed allocation must retain its pointer type.

Class-specific deallocation functions may declare the first `void*` parameter required by C++. Type aliases alone and transient conversions for placement new or external calls remain legal. This rule checks bindings and direct assignments. It does not prove how long raw storage lives or track writes through external calls.

## Dispatch and explicit inputs

Business classes can use ordinary inheritance and CRTP. LCPP023 rejects virtual methods
(including overrides and virtual destructors), virtual bases and inheritance from
polymorphic types. It checks direct virtual calls and taking a virtual method address
even when the declaration lives in a trusted header. An explicitly qualified call
such as `p->Base::read()` selects its implementation statically.

LCPP024 rejects `typeid` and `dynamic_cast`, including uses that Clang could resolve
at compile time. Type traits, typed callbacks, `std::function` and `std::any` remain
available. The plugin checks business ASTs and leaves library internals alone.

LCPP028 rejects default function arguments declared in business code, including
constructors and lambdas. Template defaults and calls using defaults supplied by
external APIs remain valid. LCPP029 rejects C-style variadic declarations, function
types and calls, including `printf` and calls through variadic function pointers.
A typed pack such as `template<class... T> void send(T... values)` remains valid.

## State and representation

- LCPP026 rejects declarations of global `operator new`, `operator delete` and their array forms. Class-specific overloads remain subject to the usual lifetime permissions.
- LCPP027 rejects `mutable` fields and lambdas. Pass the state explicitly when a callback needs to update it.
- LCPP030 rejects business union definitions and direct access to raw union members, including those from external headers. Use a tagged alternative or a typed slot. The checker does not infer the active member.
- LCPP031 rejects `const_cast` even in a module granted UNSAFE_REINTERPRET. The shared warning policy adds `-Wcast-qual` for C-style casts that discard qualifiers.

## Operators with built-in semantics

Business code may neither declare nor directly call overloads of comma, logical AND, logical OR or unary address-of. LCPP010 checks the selected overload even for explicit calls into trusted headers. Trusted implementations may use these overloads internally.

Use separate statements for sequencing, built-in short-circuit operators with explicit contextual bool conversion for guards, and built-in address-of for object identity. Binary bitwise AND, unary negation and FF pipeline composition remain available.

## Inheritance, slicing and traversal

Keep complete values intact. LCPP011 rejects copying or moving a derived object into a standalone base value, including by-value arguments, returns, explicit value casts, range loops and recognized standard container insertions. A cast to the base value still loses the derived state. Use the concrete type, a generic value parameter, or a pointer or Lease for single-object access. If a projection is intentional, construct the desired data from named fields. Initializing a base subobject as part of constructing the complete derived object remains valid.

LCPP012 rejects converting a known derived element range to a base pointer. A base subobject is not an element of a base array, even when both types have the same size. A pointer converted from an individual derived object supports single-object access. Do not subscript it, advance it or subtract pointers to infer a distance.

```cpp
Derived items[4]{};
Base* bad = items;             // LCPP012
Base* one = &items[0];         // single-object access
++one;                         // LCPP012
for (unsigned i = 0; i < 4; ++i) {
    Base* current = &items[i]; // index first, then convert
    inspect(current);          // inspect accepts a Base*
}
```

An actual array of Base objects and an array of pointers to Base remain valid. The checker follows direct upcasts, local pointer copies, reassignments, swaps and control-flow joins. It cannot recover every dynamic type from an incoming Base pointer, erased storage, an arbitrary iterator or a foreign function. Preserve the concrete element type at range boundaries.

## Explicit conversions

LCPP009 requires explicit business constructors callable with one argument, including constructors with trailing default arguments. Copy, move and deleted constructors are exempt. Declare conversion operators explicit as well. An explicit bool operator still supports conditions. Conditional explicit in C++20 must resolve to true for checked specializations.

```cpp
struct UserId {
    explicit UserId(int id);
    explicit operator bool() const;
};
void query(UserId);
void lookup(int raw) {
    UserId id{raw};
    if (id) query(id);
}
```

CMake promotes Clang's `-Wconversion` group to errors. Match units, signedness and ranges before arithmetic. Check representability before a narrowing cast. Widening conversions may still be implicit. For direct Clang commands from the repository root, use `@cmake/warnings.rsp` to match the CMake policy. The integration tests use `-isystem` for FF headers only. For CMake clients use `target_include_directories(app SYSTEM PRIVATE path/to/flux_foundry)` for that dependency. Keep business headers on normal include paths.

## Transfer and exchange

Include `<limited_cpp/move.hpp>` and `<limited_cpp/swap.hpp>`. Call these SDK primitives directly on complete mutable local variables or value parameters. Fields, array elements, dereferences, captures, static storage and globals do not qualify. Use a named extraction operation for reusable storage. A consumed binding cannot be read, captured, reassigned or refilled. Normal C++ destruction still runs.

Move and destruction must be nonthrowing. Move must not allocate or fall back to copy. The checker inspects selected constructors and direct allocation and copy sites. Review indirect effects, implicit member operations and trusted implementations separately.

Swap requires two values of the same supported type. Self-swap does nothing. The SDK uses move construction, destruction and global placement new. It needs no assignment operator. Types must tolerate replacement in place. Arrays and classes with direct const or reference members are excluded for portability across C++14 and C++20. Keep address-sensitive objects immobile. Use the SDK instead of standard swap calls in business code. STL internals keep their usual implementation.

```cpp
auto p = &x;
auto q = &y;
auto pp = &p;
lcpp::swap(p, q);    // pp still addresses p, now pointing to y.
lcpp::move(x);
read(**pp);          // y is live.
read(*q);            // LCPP101
```

Swap exchanges Lease handles without exchanging their targets. An exchange that lets a shorter-lived borrow escape is rejected. A future cross-allocator relocation operation must preserve the source on failure and consume it on success. This release provides no relocation primitive.

Use `std::exchange` when you need the previous value. For example, `return std::exchange(slot, {})` extracts a pending result. For a known non-null callback, `std::exchange(callback, nullptr)()` clears the slot before invoking it. When only the new state matters, use a fresh binding, a named mutation such as `assign` or `emplace`, or ordinary assignment for a scalar.

LCPP019 rejects directly discarded results, including explicit casts to void, discarded conditional arms, and discarded operands of the built-in comma operator. It applies to scalars and objects. The checker identifies the standard declaration, including through a using declaration. A dependent call whose overload depends on argument-dependent lookup is checked when instantiated. This is a check at the call site. It does not track the later use of a saved result or resolve calls through arbitrary function pointers.

## Structured control flow

LCPP025 rejects explicit throws, try blocks (including function try blocks), and direct
calls to `std::rethrow_exception` or `std::throw_with_nested`. Return errors as values
and use scope-bound cleanup. This rule does not prove that external calls never throw.
The checker does not impose target-wide RTTI or exception compiler flags.

LCPP020 rejects direct `goto`, computed `goto *target`, and `asm goto` in business code, including jumps introduced by macro expansion. Use loops for retries, `break` or `continue` for local exits, and early returns for failed checks. Use RAII or `lcpp::defer` for cleanup shared by several exits. Ordinary `switch` statements remain available.

## Evaluation order

CMake treats `-Wunsequenced` as an error. LCPP105 also checks conflicts between operands
whose order the language leaves open, including function arguments in C++17 and later.
It compares reads with assignments, increments, decrements, consumption, SDK exchanges
and known storage changes. Two modifications of the same binding also conflict.

```cpp
auto p = &x;
use(*p, ++x);  // LCPP105
```

Choose the intended order explicitly. To pass the old value first, write

```cpp
auto before = *p;
++x;
use(before, x);
```

Copying the pointer value alone does not read the pointee. The checker uses visible
origins for aliases and distinguishes simple non-overlapping fields. Array elements,
nested fields and possible targets at a branch join can be grouped conservatively.
Different incoming pointers may alias at runtime. The checker does not infer arbitrary
callee effects.

Built-in short circuit, comma, conditional expressions and braced initialization
retain their sequencing. In C++17 and later, assignment evaluates the right operand
first, shifts and indexing evaluate the left operand first, and the called expression
precedes its arguments. A sequenced use after consumption still violates LCPP101.

## Checked reinterpretation

Grant `UNSAFE_REINTERPRET` only to the source directories that implement the
conversion. The corresponding direct Clang option is
`-fplugin-arg-lcpp-unsafe-reinterpret=/absolute/path/to/interop`.

```cmake
limited_cpp_enable(app ROOTS src UNSAFE_REINTERPRET src/interop AUDIT_UNKNOWN)
```

```cpp
#include <limited_cpp/unsafe.hpp>

unsigned int word = 42;
auto bytes = lcpp::unsafe_reinterpret_cast<const unsigned char *>(&word);
```

LCPP017 requires a direct call to the SDK template, even in an authorized
directory. Raw reinterpret_cast and C-style or functional casts that Clang
classifies as pointer bit casts or pointer/integer reinterpretations are rejected.
The grant leaves all other checks in place. It grants no ownership, lifetime
operations or permission to remove const. The SDK accepts pointer values and
integer addresses. References are excluded.

Without NDEBUG the SDK emits one `[LCPP-REINTERPRET]` record per evaluation to
standard error. It includes the calling file, line and function, template types,
address and target alignment. Keep these logs private because they expose
addresses and source paths. A misaligned target terminates the process before
the conversion returns. An integer destination, void or an incomplete pointee
has no checkable alignment here and is marked `unchecked`. With NDEBUG the SDK
emits just the conversion. Static permissions apply in both builds.

With AUDIT_UNKNOWN the plugin also reports the known borrow source or allocation
site and byte offset at compilation. Pointer copies, direct integer address
round trips and simple offsets retain tracked origins. An opaque address or
arbitrary integer computation can lose that information. Alignment alone gives
no guarantee about the object's lifetime, type, extent or permitted access.

## Storage and object lifetime

Use `<limited_cpp/storage.hpp>` in checked storage implementations. A directory can
receive any subset of four permissions. Each grant applies to the source of the
operation, including macro expansion sites. All other business checks still run.

```cmake
limited_cpp_enable(app ROOTS src
  ALLOCATE   src/storage
  CONSTRUCT  src/storage
  DESTROY    src/storage
  DEALLOCATE src/storage src/reclaim)
```

```cpp
auto base = lcpp::allocate(&pool, 1);
auto object = lcpp::construct_at(base, 42);
lcpp::destroy_at(object);
lcpp::deallocate(&pool, base, 1);
```

The example assumes nonthrowing construction. When construction fails, release the
raw block and destroy only objects whose construction succeeded. Use a scope guard
or an owner to cover failure paths. The allocator controls alignment and allocation
failure. Check nullable allocation results before construction.

| Permission | Operation | Postcondition |
|---|---|---|
| ALLOCATE | `allocate(&pool, n)` | Raw space for n elements on success |
| CONSTRUCT | `construct_at(slot, args...)` | A live object on success |
| DESTROY | `destroy_at(object)` | The lifetime ends. Storage remains available. |
| DEALLOCATE | `deallocate(&pool, base, n)` | Clean storage returns to the allocator. |

Deallocation is one nonthrowing allocator call. It performs no destruction,
iteration, clearing or payload inspection. The allocator must honor this contract.
Keep the original base address and element count. A block that never held a
live object requires no destruction. A Lease grants no lifetime rights.

Before transferring release responsibility to another allocator handle, call
`lcpp::can_deallocate_from(dst, src)`. The destination answers whether it may
release the source's storage. A false result means keep the original allocator
or relocate explicitly. Heterogeneous queries are directional.

```cpp
struct Source { int domain; };
struct Destination {
  int domain;
  constexpr bool can_deallocate_from(Source src) const noexcept {
    return src.domain == domain;
  }
};

static_assert(lcpp::can_query_compatibility<Destination, Source>::value, "query supported");
static_assert(lcpp::can_deallocate_from(Destination{1}, Source{1}), "compatible");
static_assert(!lcpp::can_deallocate_from(Destination{1}, Source{2}), "different domains");
```

The probe checks that a const destination can query a const source, that the
result is exactly `bool`, and that the call is nonthrowing, including any copy
into the member's argument. LCPP018 rejects a query without that contract.
Identical types and empty allocators receive no implicit compatibility.
Ordinary allocate and deallocate calls do not instantiate the probe. The
[storage example](../examples/storage/lifetime.cpp) uses two handles to one pool.

LCPP014 reserves explicit destruction and deallocation in checked code for
`lcpp::destroy_at` and `lcpp::deallocate` from the SDK. Permissions authorize these
operations. Even fully authorized modules must avoid manual delete, operator
delete, free, realloc, standard allocator destruction or release, direct
`std::default_delete` and standard or ranges destruction algorithms. Ordinary
new requires allocation and construction. Global placement new requires
construction. Keep allocations from new with a matching RAII owner. Never
route them to an unrelated allocator. Normal RAII, make_unique, owner reset
and scope exit require no manual lifetime grant.

LCPP016 checks the incoming pointer when constructing or resetting a unique_ptr.
A known borrow such as `other.get()`, a tracked alias or `vector.data()` cannot
become a new owner. Transfer the existing owner by value. A genuine release
transfers cleanup responsibility and a matching owner can adopt the result.

```cpp
auto a = std::make_unique<int>(42);
auto p = a.get();
std::unique_ptr<int> b(p);       // LCPP016
auto next = lcpp::move(a);       // transfer the original owner instead
```

These checks cover recognized declarations and visible origins. A custom deleter,
unmodeled external API or unknown incoming pointer still needs an ownership contract.

LCPP015 tracks allocation sites, element offsets and the release state of
the whole block within a function. The checker follows local pointer copies,
ordinary pointer arithmetic, indexing and common placement new expressions.
Constant offsets identify distinct elements. Constant allocation counts allow
bounds and deallocation count checks. Release requires the original base even
when the extent is unknown.

```cpp
auto p = lcpp::allocate(&pool, 4);
auto q = lcpp::construct_at(p + 2, 42);
lcpp::destroy_at(q);
lcpp::deallocate(&pool, p, 4);
```

An authorized module may destroy and reconstruct individual elements through
a pointer from `unique_ptr<T[]>::get()`. Restore live elements before the
default deleter runs, including on failure paths. A borrow never grants the
right to release the array. A pointer returned by `release()` carries cleanup
responsibility. Use a matching array owner for array new.

A runtime index or differing offsets at a control-flow join can give a known
block with an unknown element. An unknown index still permits a diagnostic
after release. Construction or destruction at such an index loses precise
element state. The checker does not prove dynamic indices, allocator identity,
all alias relationships, custom allocator behavior or opaque calls. An accepted
operation with missing facts still requires the caller to uphold the contract.
No extra runtime metadata is added.

## Deferred cleanup

Include `<limited_cpp/defer.hpp>`. Each guard owns its callback by value. An active guard
invokes it once at destruction, including on early return. Guards in a scope are destroyed
in reverse construction order. Bind the result immediately. A discarded temporary runs
at the end of the expression.

```cpp
auto rollback = lcpp::defer([p]() noexcept { undo(p); });
if (!commit(p))
  return;
rollback.cancel();
```

Use `LCPP_DEFER([p]() noexcept { close(p); });` when no name is needed. The callback must
support a nonthrowing zero-argument call as an lvalue, genuine nonthrowing move and
nonthrowing destruction. Its return value is ignored. Guards cannot be copied or assigned.
`lcpp::move` transfers the pending action. `lcpp::swap` exchanges the callable and active
state between guards of the same type. Repeated cancellation is safe. Captures remain
alive until the guard is destroyed.

For inline, straight-line cleanup lambdas the checker snapshots tracked pointer
captures and applies recognized accesses, construction, destruction and release
at the guard's cleanup point. Order the guards so destruction runs before
deallocation. Conditional bodies and indirect callbacks need manual review.

The checker treats automatic destruction of a local SDK guard as a use of its tracked
captures. Cancel directly on the named guard before consuming a dependency or invalidating
borrowed storage. Cancellation does not permit a captured local address to escape.
The analysis cannot see through arbitrary wrappers, indirect cancellation or opaque callbacks.

## Observing calls

The [metrics example](../examples/metrics) exposes a single `void count_process() noexcept`
operation to business code. The trusted runner owns the TLS counter. Each worker
publishes a separate sample before exit. The runner reads those samples after joining
the workers. The checked target has no counter getter and no special annotation.
With counting disabled the hook is an inline empty function. Both builds check the
same business results. Use this pattern for instrumentation that must not drive
business decisions. The plugin does not automatically inject probes.

## Access to persistent state

LCPP022 requires top-level `const` on business variables with static storage duration.
This covers namespace variables (including `extern` declarations), static data members
and function-local statics. `constexpr` qualifies. `constinit` alone still permits writes.
Mutable `thread_local` bindings remain available under the TLS escape rules.

```cpp
struct Settings {
    static constexpr int workers = 4;  // OK
    static int current;                // LCPP022
};
int* const fixed = nullptr;            // OK
const int* replaceable = nullptr;      // LCPP022
```

This check is shallow. A `const std::unique_ptr<Data>` keeps the owner fixed and
still permits writes to `Data`. Concurrent access to the payload needs its own
synchronization. For shared mutable state, keep an Owner in the execution context
and pass a Lease explicitly.

LCPP013 separately checks escapes from persistent storage, including mutable state
declared in trusted code and thread-local storage. Return an independent snapshot or a Lease by value.
Bare reference signatures remain subject to LCPP001.

```cpp
thread_local int count;
int snapshot() { return count; }
auto writer() { return lease::access::make_rw(count); }
const int* leak() { return &count; }  // LCPP013
```

A pointer to const still observes changes. A pointer copied out of a Lease also carries
an address. The checker conservatively treats persistent pointer slots and pointer-bearing
aggregates as possible sources of borrowed access. A pointer to an immutable non-TLS
constant is allowed.

Keep TLS permissions on the owning thread. At a known asynchronous or annotated escape
boundary, send an independent value or acquire a Lease on the destination thread for
that thread's own instance. The check follows visible origins within one function.
It cannot recover a TLS origin hidden behind an opaque factory or prove thread affinity.
The owner must keep the object alive and coordinate access. Lease checks conflicting
roots in Debug. Release code must uphold the same contract.

## Storage and escape

A binding address such as `&v` differs from a pointer into v. For known operations on standard unique_ptr, vector, deque, array and basic_string, the latter includes get, data, c_str, addresses of indexed elements, front, back and at, and common iterator accessors. Copies of such handles carry their acquisition site.

After reset, release, reserve, resize, clear, shrink_to_fit, push/pop, insert, erase, emplace, assign, append, replace or a non-self SDK swap, obtain a fresh internal borrow before using it. This conservative rule applies even if the particular operation would preserve an address. The checker does not infer capacity, element ranges or whether a new element exists. Using a borrow only before the change is fine.

```cpp
auto p = v.data();
v.push_back(42);
p = v.data();        // refresh the live pointer binding
read(*p);            // v now has an element
```

Local addresses, array decay, local Lease handles and tracked copies in closures or containers must not escape through returns, outer scopes, static storage, nonlocal writes or known asynchronous boundaries. These include recognized FF flows and functions marked `[[clang::annotate("lcpp.escape")]]`. Do not obtain a raw address from a Lease with address-of, addressof, explicit arrow calls, array decay or a known storage accessor. Read a value in place or pass the permission.

## Analysis boundaries

The plugin joins live, consumed and possibly consumed states over each function's CFG. It follows local pointer loads one level at a time. Writes through a pointer update a local pointer when all paths establish the same target. Fields and array elements can share a conservative origin set. Repeating a condition does not recover path correlations. New loop-local declarations start fresh lifetimes. Consumption in functions with unsupported exception or coroutine flow is rejected.

Independent copies include scalar data, recursively independent trivially copyable aggregates and recognized standard value containers with ordinary allocators. Custom types, indirect mutations, iterator adaptors, heap ownership graphs, FF slot occupancy and cross-thread lifetimes require review. No analysis proves arbitrary library effects or whole-program memory safety.

Unknown external calls are permitted. Enable `limited_cpp_enable(app ROOTS app AUDIT_UNKNOWN)` or `-fplugin-arg-lcpp-audit-unknown` for nonblocking remarks on unmodeled calls receiving tracked local borrows. Check whether the function retains the address. Mark known escaping interfaces only after reviewing the implementation.

The [warning policy](../cmake/warnings.rsp) uses `-Werror` for every enabled warning, including warnings enabled by the host project. It applies to the entire checked C++ translation unit. The plugin's `ROOTS` and `TRUSTED` paths only control plugin diagnostics. `LCPP-AUDIT` remarks remain informational.

Clang must diagnose a construct for this policy to reject it. For example, `-Wunused-result` catches discarded `[[nodiscard]]` results, but cannot prove every error was handled. A native Clang error can stop plugin analysis for that translation unit. Repair it and rebuild to see remaining checks.
