#pragma once
// The standard applications of spec 9: FTP, Email and Print (a manager that schedules sessions
// plus one client process per session) and Database and Remote Login (a single process holding
// one long session). The client processes of FTP, Email and Print share one implementation
// (`StdClient`) because the three models differ only in their packet plan and their statistic
// group; each keeps its own process model name and FSM table.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

class StdManager;

// What a manager hands to one client process.
struct ClientMem {
    NamAppl* appl = nullptr;
    StdManager* owner = nullptr;   // the manager that owns this block
    ProHandle owner_handle{};      // ... and its process handle
    AppType type = AppType::Custom;
    std::string server;    // chosen server name ("" = let TPAL pick a random host)
    std::int32_t port = 0;
    std::string group;         // dimensioned statistic group, e.g. "Client Ftp"
    std::string global_group;  // global statistic group, e.g. "Ftp"
    std::vector<GnaRequest> requests;  // sent, in order, when the session is established
    enum class ResponseTime : std::uint8_t { None, Download, Upload } response_time = ResponseTime::None;
    enum class SizeStat : std::uint8_t { None, UploadFile, DownloadFile, PrintFile } size_stat =
        SizeStat::None;
    double file_size = 0;
};

const process::FsmDef& ftp_cli_table();
const process::FsmDef& email_cli_table();
const process::FsmDef& print_cli_table();

// One session of FTP / Email / Print (spec 9.1, 9.2, 9.3).
class StdClient final : public process::Process {
public:
    explicit StdClient(const process::FsmDef& table) : table_(&table) {}
    const process::FsmDef& fsm() const override { return *table_; }
    void bind(process::Binder& b) override;

private:
    void open_enter();
    void dispatch();
    void close_enter();
    bool finished() const { return finished_; }

    void established();
    void arrival();
    void release_mem();

    const process::FsmDef* table_;
    ClientMem* mem_ = nullptr;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    SimTime open_time_{};
    bool established_ = false;
    bool finished_ = false;
    bool closing_ = false;
    bool clean_close_ = false;
    SegmentBuffer reassembly_;
    TrafficStats traffic_;
    StatPair rt_download_, rt_upload_, size_download_, size_upload_, size_print_;
};

const process::FsmDef& ftp_mgr_table();
const process::FsmDef& email_mgr_table();
const process::FsmDef& print_mgr_table();

// The session-scheduling managers (spec 9.1, 9.2, 9.3).
class StdManager final : public process::Process {
public:
    enum class Kind : std::uint8_t { Ftp, Email, Print };
    StdManager(Kind kind, const process::FsmDef& table) : kind_(kind), table_(&table) {}
    const process::FsmDef& fsm() const override { return *table_; }
    void bind(process::Binder& b) override;

    static constexpr int kCodeFirst = -1;   // FTP get/put, Email send, Print job
    static constexpr int kCodeSecond = -2;  // Email receive
    static constexpr int kCodeEnd = -3;

    // A client process reports here, from its own `close` state, that it is finished: the
    // block is freed and the manager is told whether it may now be destroyed (it may not
    // destroy itself from inside this call - the caller does it).
    bool client_finished(ClientMem* m);

private:
    void init_enter();
    void dispatch();
    void spawn_enter();
    void end_enter();
    bool is_spawn() const { return action_ == Action::Spawn; }
    bool is_end() const { return action_ == Action::End; }

    void spawn_ftp();
    void spawn_email(bool send);
    void spawn_print();
    std::string pick_server();
    void create_client(const char* model, ClientMem mem);
    // Schedules the next request, and when it falls exactly on the end of the application also
    // cancels and re-schedules the ending interrupt so the request is processed first. The
    // reference does this in four of its five standard managers; finding P6.
    void schedule_next(SimTime at, int code);
    void schedule_end();

    enum class Action : std::uint8_t { None, Spawn, End };

    Kind kind_;
    const process::FsmDef* table_;
    NamAppl* appl_ = nullptr;
    Action action_ = Action::None;
    int code_ = 0;
    SimTime end_{};
    Evhandle end_ev_{};  // kept so the ending interrupt can be re-ordered behind a spawn (P6)
    DistAttr interarrival_, interarrival2_, size_, size2_, group_size_, group_size2_;
    double mix_ = 1.0;
    int live_clients_ = 0;
    bool ended_ = false;
    InstanceStore<ClientMem> mem_;
};

const process::FsmDef& database_mgr_table();
const process::FsmDef& rlogin_mgr_table();

// Database and Remote Login: one process, one long session, periodic transactions
// (spec 9.4, 9.5).
class TransactionMgr final : public process::Process {
public:
    enum class Kind : std::uint8_t { Database, RemoteLogin };
    TransactionMgr(Kind kind, const process::FsmDef& table) : kind_(kind), table_(&table) {}
    const process::FsmDef& fsm() const override { return *table_; }
    void bind(process::Binder& b) override;

    static constexpr int kCodeTransaction = -100;
    static constexpr int kCodeEnd = -101;

private:
    void open_enter();
    void dispatch();
    void transaction_enter();
    void response_enter();
    void send_close_enter();
    void close_enter();
    bool is_transaction() const { return ev_ == Ev::Transaction; }
    bool is_response() const { return ev_ == Ev::Response; }
    bool is_send_close() const { return ev_ == Ev::SendClose; }
    bool is_closed() const { return ev_ == Ev::Closed; }

    enum class Ev : std::uint8_t { None, Established, Transaction, Response, SendClose, Closed };

    // As StdManager's, but only Remote Login uses it: gna_database_mgr.pr.c deliberately has no
    // such block, so a Database transaction falling on the end of the application is lost there
    // too and must stay lost here. Finding P6.
    void schedule_next(SimTime at, int code);
    void schedule_end();

    Kind kind_;
    const process::FsmDef* table_;
    NamAppl* appl_ = nullptr;
    Ev ev_ = Ev::None;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    SimTime death_{};
    Evhandle end_ev_{};
    DistAttr interarrival_, size_, second_;
    double mix_ = 1.0;
    bool closing_ = false;
    SegmentBuffer reassembly_;
    TrafficStats traffic_, traffic_entry_, traffic_query_;
    StatPair rt_entry_, rt_query_, tx_size_entry_, tx_size_query_, rt_;
};

}  // namespace netlab::apps
