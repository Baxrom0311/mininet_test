#include "netlab/process/stats.hpp"

namespace netlab::process {

const RunResults::Vector* RunResults::find(std::string_view owner, std::string_view name) const {
    for (const auto& v : vectors)
        if (v.owner == owner && v.name == name) return &v;
    return nullptr;
}

results::Result<void> RunResults::write(results::RunWriter& w) const {
    for (const auto& v : vectors) {
        const std::string owner = v.owner.empty() ? std::string("global") : v.owner;
        auto vw = w.open_vector(owner, v.name);
        if (!vw) return std::unexpected(vw.error());
        for (const auto& s : v.samples) (*vw)->record(s.time, s.value);
    }
    for (const auto& [name, value] : scalars) {
        auto r = w.write_scalar("global", name, value);
        if (!r) return r;
    }
    return w.flush();
}

}  // namespace netlab::process
