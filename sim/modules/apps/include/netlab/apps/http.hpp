#pragma once
// HTTP: `gna_http_mgr` (the page model: a header object followed by the inline objects of the
// page's object rows, server selection with repeats, connection reuse and pipelining for
// HTTP 1.1, a connection per object with a per-server limit for HTTP 1.0, page abandonment and
// idle-connection expiry) and `gna_http_cli` (one transport connection, one `gna` request per
// object of a batch). Spec 9.6.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

// HTTP command codes (spec 9.6).
inline constexpr std::int32_t kHttpGet = 0;
inline constexpr std::int32_t kHttpRtrv = 1;
inline constexpr std::int32_t kHttpWait = 2;
inline constexpr std::int32_t kHttpGetWait = 3;
inline constexpr std::int32_t kHttpClose = 4;
inline constexpr std::int32_t kHttpGetClose = 5;
inline constexpr std::int32_t kHttpRtrvClose = 6;

// One batch of objects a manager asks a connection to request.
struct HttpBatch {
    std::vector<double> object_bytes;
    std::int32_t command = kHttpRtrv;
    std::string object_group;  // `Object Group Name`, empty = not used for statistics
};

// What a manager hands to one connection process.
struct HttpConnMem {
    NamAppl* appl = nullptr;
    std::string server;
    int server_index = 0;
    int key = 0;
    ProHandle manager{};
    bool close_after_batch = false;  // HTTP 1.0: the connection carries the CLOSE command
};

const process::FsmDef& http_cli_table();
const process::FsmDef& http_mgr_table();

class HttpClient final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return http_cli_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeClose = -8;  // the manager asks the connection to close

private:
    void open_enter();
    void dispatch();
    void closed_enter();
    bool is_closed() const { return closed_; }

    void send_batch();
    void arrival();

    HttpConnMem* mem_ = nullptr;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    HttpBatch batch_;
    bool have_batch_ = false;
    bool established_ = false;
    bool closed_ = false;
    bool closing_ = false;
    int outstanding_ = 0;
    DistAttr request_size_;
    SegmentBuffer reassembly_;
    TrafficStats traffic_;
    StatPair object_rt_, downloaded_objects_;
};

class HttpMgr final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return http_mgr_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeOpenPage = -4;
    static constexpr int kCodeHeaderDone = -5;
    static constexpr int kCodeBatchDone = -6;
    static constexpr int kCodeClientClosed = -7;
    static constexpr int kCodeEnd = -3;
    static constexpr int kCodeExpiry = -9;

private:
    struct Conn {
        ProHandle client{};
        std::string server;
        int key = 0;
        bool open = true;
        bool busy = false;
        int batch_size = 0;
        int gen = 0;  // the page this connection is working for
        Evhandle expiry{};
    };

    void init_enter();
    void dispatch();
    void first_page_enter();
    void inline_enter();
    void retrieved_enter();
    void client_closed_enter();
    void end_enter();
    bool is_first_page() const { return ev_ == Ev::FirstPage; }
    bool is_inline() const { return ev_ == Ev::Inline; }
    bool is_retrieved() const { return ev_ == Ev::Retrieved; }
    bool is_client_closed() const { return ev_ == Ev::ClientClosed; }
    bool is_end() const { return ev_ == Ev::End; }

    std::string pick_server(std::size_t row);
    Conn* connection_for(const std::string& server, bool force_new);
    void send_to(Conn& c, HttpBatch batch);
    void start_pending();
    void page_over();
    void abandon_page();
    void release_conn(int key);
    void end_manager();

    enum class Ev : std::uint8_t { None, FirstPage, Inline, Retrieved, ClientClosed, End };

    NamAppl* appl_ = nullptr;
    Ev ev_ = Ev::None;
    int ev_key_ = 0;
    SimTime end_{};
    SimTime page_start_{};
    bool page_active_ = false;
    bool header_done_ = false;
    int objects_total_ = 0, objects_done_ = 0;
    int next_key_ = 1;
    int page_gen_ = 0;
    std::string header_server_;
    int repeats_left_ = 0;
    std::vector<Conn> conns_;
    // (server name, object size) of the objects not requested yet
    std::vector<std::pair<std::string, double>> pending_;
    std::map<std::string, int> active_per_server_;
    std::map<std::size_t, std::vector<tpal::ActualServer>> row_servers_;
    std::vector<DistAttr> row_object_size_, row_object_count_;
    std::vector<std::string> row_group_;
    DistAttr page_interarrival_, max_idle_, pages_per_server_, request_size_;
    double initial_repeat_ = 1.0;
    int version_ = 1;
    int max_connections_ = 4;
    int pipelined_ = -1;
    bool ending_ = false;
    InstanceStore<HttpConnMem> mem_;
    std::vector<HttpConnMem*> conn_mems_;  // the live connection blocks, in creation order
    StatPair page_rt_, downloaded_pages_, cancelled_;
};

}  // namespace netlab::apps
