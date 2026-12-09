#pragma once
// `gna_profile_mgr`: one process per running profile instance. It starts the profile's
// application rows according to the operation mode, repeats them according to the
// repeatability, gives each instance its duration and traffic scaling, and ends the profile at
// its death time (spec 8).
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

const process::FsmDef& profile_mgr_table();

// The process model name of the application manager for one application kind (spec 8.3).
std::string manager_model(AppKind k);

class ProfileMgr final : public process::Process {
public:
    explicit ProfileMgr(EnvPtr env) : env_(std::move(env)) {}
    const process::FsmDef& fsm() const override { return profile_mgr_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeProfileEnd = -2;
    static constexpr int kCloseBase = 1000;  // close of row i = kCloseBase + i

private:
    struct Row {
        double repetitions_left = -1;  // < 0 = unlimited
        int instances = 0;             // instances of this row currently running
        bool started = false;
        bool finished = false;
        SimTime last_end{};
    };

    void init_enter();
    void idle_exit();
    void spawn_enter();
    void close_enter();
    void end_enter();
    bool is_spawn() const { return action_ == Action::Spawn; }
    bool is_close() const { return action_ == Action::Close; }
    bool is_end() const { return action_ == Action::End; }

    void schedule_first_start(std::size_t row);
    void schedule_end(SimTime at);
    double application_duration(std::size_t row, double& raw_outcome);
    void next_row(std::size_t finished_row);
    void start_row(std::size_t row, SimTime at);

    enum class Action { None, Spawn, Close, End };

    EnvPtr env_;
    ProfileMem* mem_ = nullptr;
    Action action_ = Action::None;
    std::size_t ev_row_ = 0;
    SimTime death_{};
    bool ends_with_apps_ = false;
    int instances_per_spawn_ = 1;
    double first_scaling_ = 1.0;
    std::vector<Row> rows_;
    Evhandle end_ev_{};
};

}  // namespace netlab::apps
