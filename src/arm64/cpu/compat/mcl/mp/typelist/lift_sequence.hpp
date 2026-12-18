#pragma once
#include <utility>
#include "mcl/mp/typelist/list.hpp"
namespace mcl::mp {
template <typename> struct elixir_sequence;
template <typename T,T... values>
struct elixir_sequence<std::integer_sequence<T, values...>> {
  using type = list<std::integral_constant<T, values>...>;
};
template <class VL>
using lift_sequence = typename elixir_sequence<VL>::type;
}
