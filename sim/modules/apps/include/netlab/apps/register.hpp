#pragma once
// Registration of the application-layer process models and formats in a Network.
#include <memory>

#include "netlab/apps/config.hpp"
#include "netlab/process/module.hpp"

namespace netlab::apps {

// Registers the `gna` / TPAL formats and every application-layer process model:
// application_config, profile_config, task_config, tpal_v3, gna_clsvr_mgr, gna_profile_mgr,
// the standard application managers and clients, the voice/video parties, the custom
// application framework and the traffic generators (simple_source, bursty_source).
// All models share one AppsEnv, so there is no global state.
void register_models(process::Network& net, EnvPtr env);

// Factories (internal; one per translation unit that defines a model).
std::unique_ptr<process::Process> make_application_config(EnvPtr env);
std::unique_ptr<process::Process> make_profile_config(EnvPtr env);
std::unique_ptr<process::Process> make_task_config(EnvPtr env);

}  // namespace netlab::apps
