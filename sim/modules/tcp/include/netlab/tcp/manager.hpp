#pragma once
// `tcp_manager_v3`: the root process of the node's TCP module (sim/docs/spec-tcp.md section 3).
// It owns the TCB list and the dispatch table, allocates connection ids and ephemeral ports,
// demultiplexes segments from IP and commands from applications to the per-connection child,
// answers unmatched segments with a RST and writes the node-level statistics.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "netlab/process/process.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/tcb.hpp"

namespace netlab::tcp {

class TcpManager final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // Introspection for tests.
    const std::vector<std::shared_ptr<TcpTcb>>& tcbs() const { return tcbs_; }
    const TcpShared& shared() const { return *shared_; }
    int next_conn_id() const { return conn_id_new_; }

private:
    // states
    void init_enter();
    void active_enter();
    void active_exit();
    void do_open();
    void do_send();
    void do_receive();
    void do_close();
    void do_abort();
    void do_seg_rcv();
    void do_status();
    // conditions
    bool is_fail_recover() const;
    bool is_open_cmd() const;
    bool is_app_stream() const;
    bool is_receive_cmd() const;
    bool is_close_cmd() const;
    bool is_abort_cmd() const;
    bool is_net_stream() const;
    bool is_status_cmd() const;
    bool is_endsim() const;

    // helpers
    TcpTcb* tcb_from_id(int conn_id, int local_key);
    TcpTcb* tcb_from_addrs(int local_key, int remote_key, int local_port, netaddr::Ipv4Address rem_addr, int rem_port);
    TcpTcb* tcb_listen_from_addrs(int local_port, netaddr::Ipv4Address rem_addr, int rem_port);
    TcpTcb* tcb_best_match(int local_port, netaddr::Ipv4Address rem_addr, int rem_port);
    int insert_dispatch(std::shared_ptr<TcpTcb> tcb);
    void remove_dispatch(int key);
    void advance_next_port(int local_port);
    void register_conn_stats(TcpTcb& tcb, bool passive);
    void send_rst(const SegFields& in, netaddr::Ipv4Address local_addr, netaddr::Ipv4Address rem_addr, Seq seq,
                  bool with_ack, Seq ack);
    void invoke_child(TcpTcb& tcb, TcpEvent& e);
    void drop_tcb(const TcpTcb* tcb);
    void log(const std::string& text);
    void write_load_stats(std::uint64_t bytes, const TcpTcb* tcb);
    void publish_next_port();

    std::unique_ptr<TcpShared> shared_ = std::make_unique<TcpShared>();
    std::vector<std::shared_ptr<TcpTcb>> dispatch_;  // dispatch table; index == key
    std::vector<std::shared_ptr<TcpTcb>> tcbs_;      // ordered list, insertion at tail
    int conn_id_new_ = 1;
    TcpEvent event_;
    TcpChildMem child_mem_;
    process::ObjId node_ = process::kInvalidObjId;
    bool threshold_logged_ = false;
};

}  // namespace netlab::tcp
