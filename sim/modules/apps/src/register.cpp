#include <functional>

#include "netlab/apps/register.hpp"

#include "netlab/apps/common.hpp"
#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/custom.hpp"
#include "netlab/apps/http.hpp"
#include "netlab/apps/media.hpp"
#include "netlab/apps/profile.hpp"
#include "netlab/apps/std_apps.hpp"
#include "netlab/apps/traf_gen.hpp"
#include "netlab/apps/tpal.hpp"

namespace netlab::apps {

void register_models(process::Network& net, EnvPtr env) {
    register_formats(net.formats());
    auto& reg = net.models();
    (void)reg.add("application_config", [env] { return make_application_config(env); });
    (void)reg.add("profile_config", [env] { return make_profile_config(env); });
    (void)reg.add("task_config", [env] { return make_task_config(env); });
    auto add = [&reg](const char* name, std::function<std::unique_ptr<process::Process>()> f) {
        (void)reg.add(name, std::move(f));
    };
    add("tpal_v3", [env] { return std::unique_ptr<process::Process>(std::make_unique<tpal::TpalRoot>(env)); });
    add("gna_clsvr_mgr", [env] { return std::unique_ptr<process::Process>(std::make_unique<ClsvrMgr>(env)); });
    add("gna_profile_mgr", [env] { return std::unique_ptr<process::Process>(std::make_unique<ProfileMgr>(env)); });
    add("gna_ftp_mgr", [] {
        return std::unique_ptr<process::Process>(std::make_unique<StdManager>(StdManager::Kind::Ftp, ftp_mgr_table()));
    });
    add("gna_email_mgr", [] {
        return std::unique_ptr<process::Process>(
            std::make_unique<StdManager>(StdManager::Kind::Email, email_mgr_table()));
    });
    add("gna_print_mgr", [] {
        return std::unique_ptr<process::Process>(
            std::make_unique<StdManager>(StdManager::Kind::Print, print_mgr_table()));
    });
    add("gna_ftp_cli", [] { return std::unique_ptr<process::Process>(std::make_unique<StdClient>(ftp_cli_table())); });
    add("gna_email_cli",
        [] { return std::unique_ptr<process::Process>(std::make_unique<StdClient>(email_cli_table())); });
    add("gna_print_cli",
        [] { return std::unique_ptr<process::Process>(std::make_unique<StdClient>(print_cli_table())); });
    add("gna_http_mgr", [] { return std::unique_ptr<process::Process>(std::make_unique<HttpMgr>()); });
    add("gna_http_cli", [] { return std::unique_ptr<process::Process>(std::make_unique<HttpClient>()); });
    add("gna_voice_calling_mgr", [] {
        return std::unique_ptr<process::Process>(std::make_unique<VoiceMgr>(false, voice_calling_table()));
    });
    add("gna_voice_called_mgr", [] {
        return std::unique_ptr<process::Process>(std::make_unique<VoiceMgr>(true, voice_called_table()));
    });
    add("gna_video_calling_mgr", [] {
        return std::unique_ptr<process::Process>(std::make_unique<VideoMgr>(false, video_calling_table()));
    });
    add("gna_video_called_mgr", [] {
        return std::unique_ptr<process::Process>(std::make_unique<VideoMgr>(true, video_called_table()));
    });
    add("gna_custom_app_mgr", [] { return std::unique_ptr<process::Process>(std::make_unique<CustomAppMgr>()); });
    add("gna_task_mgr", [] { return std::unique_ptr<process::Process>(std::make_unique<TaskMgr>()); });
    add("gna_phase_cli", [] { return std::unique_ptr<process::Process>(std::make_unique<PhaseCli>()); });
    add("simple_source", [] { return std::unique_ptr<process::Process>(std::make_unique<SimpleSource>()); });
    add("bursty_source", [] { return std::unique_ptr<process::Process>(std::make_unique<BurstySource>()); });
    add("gna_database_mgr", [] {
        return std::unique_ptr<process::Process>(
            std::make_unique<TransactionMgr>(TransactionMgr::Kind::Database, database_mgr_table()));
    });
    add("gna_rlogin_mgr", [] {
        return std::unique_ptr<process::Process>(
            std::make_unique<TransactionMgr>(TransactionMgr::Kind::RemoteLogin, rlogin_mgr_table()));
    });
}

}  // namespace netlab::apps
