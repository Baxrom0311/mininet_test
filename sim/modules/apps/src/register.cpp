#include "netlab/apps/register.hpp"

#include "netlab/apps/common.hpp"
#include "netlab/apps/tpal.hpp"

namespace netlab::apps {

void register_models(process::Network& net, EnvPtr env) {
    register_formats(net.formats());
    auto& reg = net.models();
    (void)reg.add("application_config", [env] { return make_application_config(env); });
    (void)reg.add("profile_config", [env] { return make_profile_config(env); });
    (void)reg.add("task_config", [env] { return make_task_config(env); });
    (void)reg.add("tpal_v3", [env] { return std::unique_ptr<process::Process>(std::make_unique<tpal::TpalRoot>(env)); });
}

}  // namespace netlab::apps
