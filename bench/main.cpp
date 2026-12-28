#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#include <lease.hpp>
#include "chain.hpp"
#include "compat/dynamic_array.h"
#undef preallocate
#ifndef SEPARATE
#include "chain.cpp"
#endif

namespace la = lease::access;
using Clock = std::chrono::steady_clock;
using Run = Word (*)(unsigned);
static volatile Word sink;
static Small small_data[64];
static Large large_data[64];
struct Table { Word data[2048]; };
static Table table;

static void require(bool ok) {
    if (!ok) { std::fprintf(stderr, "benchmark invariant failed\n"); std::abort(); }
}
static Word next_word(Word x) { return x * 6364136223846793005ULL + 1; }

// Keep these symbols visible in the optimized executable for assembly comparison.
extern "C" Word plain_read(const Table* x, Word i) { return x->data[i & 2047]; }
extern "C" Word adapted_read(const Table* x, Word i) {
    return la::access(la::value(x))->data[i & 2047];
}
template<class V> static Word via_lease(V v, Word i) {
    return la::access(v)->data[i & 2047];
}
template<int Variant> Word reads(unsigned count) {
    Word i = 7;
    if (Variant < 2) {
        for (unsigned k = 0; k < count; ++k)
            i = Variant == 0 ? plain_read(&table, i) : adapted_read(&table, i);
    } else if (Variant == 2) {
        auto ro = la::make_ro(table);
        for (unsigned k = 0; k < count; ++k) i = via_lease(ro, i);
    } else {
        auto ro = la::make_ro<la::shared>(table);
        for (unsigned k = 0; k < count; ++k) i = via_lease(ro, i);
    }
    return i;
}

template<int Variant> Word packets(unsigned count) {
    Word x = 19;
    for (unsigned k = 0; k < count; ++k) {
        unsigned j = x & 63;
        switch (Variant) {
        case 0: x = first::forward_small(std::move(small_data[j])); break;
        case 1: x = first::value_small(std::move(small_data[j])); break;
        case 2: x = first::forward_large(std::move(large_data[j])); break;
        case 3: x = first::value_large(std::move(large_data[j])); break;
        case 4: x = first::pointer_large(&large_data[j]); break;
        }
    }
    return x;
}

template<bool ByValue> Word owners(unsigned count) {
    Owner p(new Word(17));
    for (unsigned k = 0; k < count; ++k) {
        // Keep each round trip observable without allocating per iteration.
        asm volatile("" : : "r"(p.get()) : "memory");
        p = ByValue ? first::value_owner(std::move(p)) : first::forward_owner(std::move(p));
    }
    require(p && *p == 17 + count);
    return *p;
}

using Vec = std::vector<Word>;
using Arr = DirectUI::dynamic_array<Word>;
static void append(Vec& a, Word x) { a.push_back(x); }
static void append(Arr& a, Word x) { require(a.push_back(x)); }
static void edit(Vec& a, unsigned i, Word x) {
    a.insert(a.begin()+i, x);
    a.erase(a.begin()+i+5);
}
static void edit(Arr& a, unsigned i, Word x) {
    require(a.insert(i, x));
    require(a.erase(i+5));
}
template<class C, bool Preallocate = false> Word growth(unsigned count) {
    Word check = 0;
    for (unsigned k = 0; k < count; ++k) {
        C a;
        a.reserve(Preallocate ? 8192 : 8);
        for (unsigned i = 0; i < 8192; ++i) append(a, i + k);
        asm volatile("" : : "r"(a.data()) : "memory");
        require(a.size() == 8192);
        check += a[k & 8191];
    }
    return check;
}
template<class C> Word edits(unsigned count) {
    C a;
    a.reserve(2048);
    for (unsigned j = 0; j < 1024; ++j) append(a, j);
    for (unsigned k = 0; k < count; ++k) edit(a, 256 + (k & 511), k);
    require(a.size() == 1024);
    Word x = 1;
    for (Word v : a) x = next_word(x) ^ v;
    return x;
}

using OwnerVec = std::vector<Owner>;
using OwnerArr = DirectUI::dynamic_array<Owner>;
static void append(OwnerVec& a, Owner x) { a.push_back(std::move(x)); }
static void append(OwnerArr& a, Owner x) { require(a.push_back(std::move(x))); }
static void rotate_owner(OwnerVec& a, unsigned i) {
    Owner x = std::move(a[i]);
    a.erase(a.begin()+i);
    a.insert(a.begin()+i+5, std::move(x));
}
static void rotate_owner(OwnerArr& a, unsigned i) {
    Owner x = std::move(a[i]);
    require(a.erase(i));
    require(a.insert(i+5, std::move(x)));
}
template<class C> Word owner_edits(unsigned count) {
    C a;
    a.reserve(1024);
    for (unsigned j = 0; j < 1024; ++j) append(a, Owner(new Word(j)));
    for (unsigned k = 0; k < count; ++k) rotate_owner(a, 256 + (k & 511));
    require(a.size() == 1024);
    Word x = 1;
    for (auto& v : a) {
        require(bool(v));
        x = next_word(x) ^ *v;
    }
    return x;
}

static double measure(Run run, unsigned n) {
    auto start = Clock::now();
    sink = run(n);
    return std::chrono::duration<double,std::nano>(Clock::now() - start).count();
}
static void compare(const char* label, Run base, Run test) {
    unsigned n = 8;
    while (measure(base, n) < 2000000 && n < (1u << 25)) n *= 2;
    require(base(n) == test(n));
    for (int i = 0; i < 13; ++i) {
        double a, b;
        if (i % 2) { a = measure(base,n); b = measure(test,n); }
        else { b = measure(test,n); a = measure(base,n); }
        std::printf("%s,%d,%u,%.6f,%.6f\n", label, i, n, a/n, b/n);
    }
}

int main() {
    Word seed = 111;
    for (auto& t : small_data) for (auto& x : t.words) x = (seed = next_word(seed)) >> 16;
    for (auto& t : large_data) for (auto& x : t.words) x = (seed = next_word(seed)) >> 16;
    for (auto& x : table.data) x = (seed = next_word(seed)) >> 16;
    std::puts("case,pair,iterations,base_ns,test_ns");
#ifndef SEPARATE
    compare("adapter", reads<0>, reads<1>);
    compare("bare_ro", reads<0>, reads<2>);
    compare("shared_ro", reads<0>, reads<3>);
    compare("grow_8192", growth<Vec>, growth<Arr>);
    compare("reserved_8192", growth<Vec,true>, growth<Arr,true>);
    compare("owner_edits", owner_edits<OwnerVec>, owner_edits<OwnerArr>);
    compare("insert_erase", edits<Vec>, edits<Arr>);
#endif
    compare("packet16", packets<0>, packets<1>);
    compare("packet256", packets<2>, packets<3>);
    compare("pointer256", packets<2>, packets<4>);
    compare("unique_ptr", owners<false>, owners<true>);
}
