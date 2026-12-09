// Registry::global(): the process-wide registry. It lives in netlab_cli (not in
// netlab_cli_registry) because it is the only place that knows about plugins, and a plugin
// links the registry library - the dependency must not run the other way.
#include "netlab/cli/registry.hpp"

namespace netlab::cli {

const Registry& Registry::global() {
    // Built once and never destroyed (no destruction order to depend on). The pointer lives in
    // static storage, so the leak checker sees it as a root.
    static Registry* instance = [] {
        auto* r = new Registry();
        register_builtins(*r);
        detail::register_plugins(*r);
        return r;
    }();
    return *instance;
}

}  // namespace netlab::cli
