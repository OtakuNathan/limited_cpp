#include "chain.hpp"

#if !defined(STAGE) || STAGE == 3
namespace last {
    // Identical sinks for both passing strategies, including a by-value boundary.
    Word small(Small x) { return sum(&x); }
    Word large(Large x) { return sum(&x); }
    Word pointer_large(const Large* x) { return sum(x); }
    Owner owner(Owner x) { ++*x; return x; }
}
#else
namespace last {
    Word small(Small);
    Word large(Large);
    Word pointer_large(const Large*);
    Owner owner(Owner);
}
#endif

#if !defined(STAGE) || STAGE == 2
namespace second {
    Word forward_small(Small&& x) { return last::small(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Word value_small(Small x) { return last::small(std::move(x)); }
#endif
    Word forward_large(Large&& x) { return last::large(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Word value_large(Large x) { return last::large(std::move(x)); }
#endif
    Word pointer_large(const Large* x) { return last::pointer_large(x); }
    Owner forward_owner(Owner&& x) { return last::owner(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Owner value_owner(Owner x) { return last::owner(std::move(x)); }
#endif
}
#endif

#if !defined(STAGE) || STAGE == 1
namespace first {
    Word forward_small(Small&& x) { return second::forward_small(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Word value_small(Small x) { return second::value_small(std::move(x)); }
#endif
    Word forward_large(Large&& x) { return second::forward_large(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Word value_large(Large x) { return second::value_large(std::move(x)); }
#endif
    Word pointer_large(const Large* x) { return second::pointer_large(x); }
    Owner forward_owner(Owner&& x) { return second::forward_owner(std::move(x)); }
#ifndef LCPP_SEPARATE_VALUE
    Owner value_owner(Owner x) { return second::value_owner(std::move(x)); }
#endif
}
#endif
