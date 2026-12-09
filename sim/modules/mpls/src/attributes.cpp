#include "netlab/mpls/attributes.hpp"

namespace netlab::mpls::attr {

double lifetime_multiplier_from_symbol(std::string_view symbol) {
    for (const auto& [name, value] : kLifetimeMultiplierSymbols) {
        if (name == symbol) return value;
    }
    return 3.0;  // the documented default
}

}  // namespace netlab::mpls::attr
