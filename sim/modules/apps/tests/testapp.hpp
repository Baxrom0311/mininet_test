#pragma once
// A minimal application process model for the TPAL tests: it does what every real application
// manager does (register a service, open a passive session, open an active session, send a
// `gna` request, answer it) and nothing else, so the TPAL behaviour can be checked on its own.
#include <optional>
#include <string>

#include "netlab/apps/common.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps::testing {
namespace kp = netlab::process::kp;

class TestApp final : public process::Process {
public:
    static const process::FsmDef& table() {
        static const process::FsmDef def = [] {
            process::FsmDef d;
            d.model = "test_app";
            d.initial = "init";
            d.states = {process::StateDef{"init", true, "init", "", ""},
                        process::StateDef{"wait", false, "", "handle", ""}};
            d.transitions = {process::TransitionDef{"init", "wait", "default", "", "tr_0"},
                             process::TransitionDef{"wait", "wait", "default", "", "tr_1"}};
            d.attributes = {
                process::AttrDef{"Role", process::AttrValue{std::string("client")}, "", "", {}},
                process::AttrDef{"Peer", process::AttrValue{std::string("")}, "", "", {}},
                process::AttrDef{"Service", process::AttrValue{std::string("svc")}, "", "", {}},
                process::AttrDef{"Protocol", process::AttrValue{std::string("ddp")}, "", "", {}},
                process::AttrDef{"Port", process::AttrValue{std::int64_t{80}}, "", "", {}},
                process::AttrDef{"Request Bytes", process::AttrValue{1000.0}, "", "", {}},
                process::AttrDef{"Response Bytes", process::AttrValue{200.0}, "", "", {}},
                process::AttrDef{"Sessions", process::AttrValue{std::int64_t{1}}, "", "", {}},
                process::AttrDef{"Start", process::AttrValue{1.0}, "", "", {}},
            };
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override {
        b.exec("init", &TestApp::init_enter);
        b.exec("handle", &TestApp::handle);
    }

    static constexpr int kCodeConfigure = 1;
    static constexpr int kCodeStart = 2;

private:
    void init_enter() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        role_ = kp::op_ima_obj_attr_get_str(self, "Role").value_or("client");
        peer_ = kp::op_ima_obj_attr_get_str(self, "Peer").value_or("");
        service_ = kp::op_ima_obj_attr_get_str(self, "Service").value_or("svc");
        protocol_ = kp::op_ima_obj_attr_get_str(self, "Protocol").value_or("ddp");
        port_ = static_cast<std::int32_t>(kp::op_ima_obj_attr_get_int32(self, "Port").value_or(80));
        request_bytes_ = kp::op_ima_obj_attr_get_dbl(self, "Request Bytes").value_or(1000);
        response_bytes_ = kp::op_ima_obj_attr_get_dbl(self, "Response Bytes").value_or(200);
        sessions_wanted_ = static_cast<int>(kp::op_ima_obj_attr_get_int32(self, "Sessions").value_or(1));
        start_ = kp::op_ima_obj_attr_get_dbl(self, "Start").value_or(1);
        st_received_ = kp::op_stat_reg("Test.Received (bytes)", process::kStatIndexNone, process::StatScope::Local)
                           .value_or(Stathandle{});
        st_rtt_ = kp::op_stat_reg("Test.Response Time (sec)", process::kStatIndexNone, process::StatScope::Local)
                      .value_or(Stathandle{});
        st_open_failed_ =
            kp::op_stat_reg("Test.Open Failed", process::kStatIndexNone, process::StatScope::Local)
                .value_or(Stathandle{});
        st_local_port_ =
            kp::op_stat_reg("Test.Local Port", process::kStatIndexNone, process::StatScope::Local)
                .value_or(Stathandle{});
        st_events_ = kp::op_stat_reg("Test.Event", process::kStatIndexNone, process::StatScope::Local)
                         .value_or(Stathandle{});
        (void)kp::op_intrpt_schedule_self(kp::op_sim_time().value_or(SimTime{}), kCodeConfigure);
    }

    void handle() {
        const auto type = kp::op_intrpt_type().value_or(process::IntrptType::Invalid);
        const int code = kp::op_intrpt_code().value_or(0);
        if (type == process::IntrptType::Self && code == kCodeConfigure) {
            configure();
        } else if (type == process::IntrptType::Self && code == kCodeStart) {
            start_sessions();
        } else if (type == process::IntrptType::Remote) {
            (void)kp::op_stat_write(st_events_, static_cast<double>(code));
            // Like the real client/server manager, a server opens a fresh passive session as
            // soon as a remote client has taken the standing one (spec 7.6).
            if (role_ == "server" && code == tpal::kEvIndOpen) open_passive();
        } else if (type == process::IntrptType::Stream) {
            arrival();
        }
    }

    void configure() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        const ObjId node = kp::op_id_parent(self).value_or(kInvalidObjId);
        auto t = tpal::find_tpal_module(node);
        if (!t) return;
        tpal_ = *t;
        if (role_ == "server") {
            ServiceRecord r;
            r.protocol = protocol_;
            r.service = service_;
            r.port = port_;
            r.popularity = kSelectionWeightDefault;
            (void)tpal::service_register(tpal_, r);
            open_passive();
        } else {
            (void)kp::op_intrpt_schedule_self(SimTime::from_seconds(start_), kCodeStart);
        }
    }

    void open_passive() {
        tpal::OpenRequest req;
        req.active = false;
        req.service = service_;
        req.protocol = protocol_;
        req.local_port = port_;
        req.remote_port = tpal::kPortUnspec;
        auto open = tpal::session_open(tpal_, req);
        if (open && open->ok()) passive_ = *open;
    }

    void start_sessions() {
        for (int i = 0; i < sessions_wanted_; ++i) {
            tpal::OpenRequest req;
            req.active = true;
            req.remote_address = peer_;
            req.service = service_;
            req.protocol = protocol_;
            req.remote_port = tpal::kPortUnspec;
            auto open = tpal::session_open(tpal_, req);
            if (!open || !open->ok()) {
                (void)kp::op_stat_write(st_open_failed_, 1.0);
                continue;
            }
            (void)kp::op_stat_write(st_local_port_, static_cast<double>(open->local_port));
            GnaRequest r;
            r.type = AppType::Custom;
            r.bytes = request_bytes_;
            r.response_bytes = response_bytes_;
            r.response_count = 1;
            r.app_name = service_;
            auto pk = gna_pk_create(r);
            if (!pk) continue;
            (void)tpal::session_send(std::move(*pk), 0, open->req_ici);
            active_.push_back(*open);
        }
    }

    void arrival() {
        auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
        if (!pk) return;
        auto h = gna_header(*pk);
        const double bytes = h ? static_cast<double>(h->bits) / 8.0 : 0;
        (void)kp::op_stat_write(st_received_, bytes);
        std::int64_t session = tpal::kSessionNil;
        if (auto ici = kp::op_intrpt_ici(); ici && *ici)
            if (auto v = kp::op_ici_attr_get_int64(**ici, "Session ID")) session = *v;
        if (role_ == "server" && h && h->response_count > 0) {
            // generic server: a copy of the request resized to the response size
            auto resp = kp::op_pk_copy(*pk);
            if (resp) {
                (void)kp::op_pk_total_size_set(*resp, static_cast<std::uint64_t>(h->response_bits));
                (void)kp::op_pk_nfd_set_int32(*resp, "response count", 0);
                auto ici = tpal::make_session_ici(session);
                if (ici) (void)tpal::session_send(std::move(*resp), 0, *ici);
            }
        } else if (role_ == "client") {
            const SimTime now = kp::op_sim_time().value_or(SimTime{});
            const SimTime stamp = kp::op_pk_stamp_time_get(*pk).value_or(now);
            (void)kp::op_stat_write(st_rtt_, (now - stamp).seconds());
        }
        (void)kp::op_pk_destroy(*pk);
    }

    std::string role_, peer_, service_, protocol_;
    std::int32_t port_ = 80;
    double request_bytes_ = 1000, response_bytes_ = 200, start_ = 1;
    int sessions_wanted_ = 1;
    ObjId tpal_ = kInvalidObjId;
    std::optional<tpal::OpenResult> passive_;
    std::vector<tpal::OpenResult> active_;
    Stathandle st_received_, st_rtt_, st_open_failed_, st_local_port_, st_events_;
};

inline void register_test_app(process::Network& net) {
    (void)net.models().add("test_app", [] { return std::unique_ptr<process::Process>(std::make_unique<TestApp>()); });
}

}  // namespace netlab::apps::testing
