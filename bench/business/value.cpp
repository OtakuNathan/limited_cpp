#include "../chain.hpp"
#include <limited_cpp/move.hpp>

namespace last {
Word small(Small);
Word large(Large);
Owner owner(Owner);
} // namespace last

#if STAGE == 2
namespace second {
Word value_small(Small x) { return last::small(lcpp::move(x)); }
Word value_large(Large x) { return last::large(lcpp::move(x)); }
Owner value_owner(Owner x) { return last::owner(lcpp::move(x)); }
} // namespace second
#elif STAGE == 1
namespace first {
Word value_small(Small x) { return second::value_small(lcpp::move(x)); }
Word value_large(Large x) { return second::value_large(lcpp::move(x)); }
Owner value_owner(Owner x) { return second::value_owner(lcpp::move(x)); }
} // namespace first
#endif
