#pragma once
#include <cstdint>
#include <memory>
#include <utility>

using Word = std::uint64_t;
template<int N> struct Packet { Word words[N]; };
using Small = Packet<2>;
using Large = Packet<32>;
using Owner = std::unique_ptr<Word>;

template<int N>
inline Word sum(const Packet<N>* p) {
    Word s = 0;
    for (auto x : p->words) s += x;
    return s;
}

// Compile all three stages together or place each in a distinct translation unit.
#define DECLARE_STAGE(name) \
namespace name { \
    Word forward_small(Small&&); Word value_small(Small); \
    Word forward_large(Large&&); Word value_large(Large); \
    Word pointer_large(const Large*); \
    Owner forward_owner(Owner&&); Owner value_owner(Owner); \
}
DECLARE_STAGE(first)
DECLARE_STAGE(second)
#undef DECLARE_STAGE
