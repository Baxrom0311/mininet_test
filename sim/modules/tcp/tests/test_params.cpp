// TCP Parameters: base defaults, symbol maps, presets and the flavour derivation (spec-tcp.md
// sections 4.5, 7.1, 7.2; acceptance tests T-32 and T-40).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/tcp/params.hpp"

using namespace netlab;
using namespace netlab::tcp;
using Catch::Matchers::WithinAbs;

TEST_CASE("base attribute defaults match the attribute table") {
    TcpParams p;
    CHECK(p.mss == TCPC_MSS_AUTO_ASSIGNED);
    CHECK(p.recv_buffer == 8760);
    CHECK(p.recv_buffer_adjust == BufferAdjust::none);
    CHECK(p.recv_buffer_threshold == 0.0);
    CHECK(p.delayed_ack == DelayedAckMode::segment_and_clock);
    CHECK_THAT(p.max_ack_delay, WithinAbs(0.2, 1e-12));
    CHECK(p.max_ack_segments == 2);
    CHECK(p.slow_start_initial_count == 2);
    CHECK(p.fast_retransmit == false);
    CHECK(p.dup_ack_threshold == 3);
    CHECK(p.fast_recovery == FastRecovery::none);
    CHECK(p.window_scaling == OptStatus::disabled);
    CHECK(p.sack == OptStatus::disabled);
    CHECK(p.ecn == OptStatus::disabled);
    CHECK(p.segment_send_threshold == SendThreshold::mss_boundary);
    CHECK(p.active_conn_threshold == -1);
    CHECK(p.nagle == NagleMode::disabled);
    CHECK(p.karn == true);
    CHECK(p.timestamp == OptStatus::disabled);
    CHECK(p.timestamp_clock_tick_ms == 500.0);
    CHECK(p.initial_seq_num == TCPC_ISS_AUTO_COMPUTE);
    CHECK(p.retrans.mode == RetransLimitMode::attempts_based);
    CHECK(p.retrans.connect_attempts == 3);
    CHECK(p.retrans.data_attempts == 6);
    CHECK_THAT(p.retrans.connect_interval, WithinAbs(180.0, 1e-12));
    CHECK_THAT(p.retrans.data_interval, WithinAbs(480.0, 1e-12));
    CHECK_THAT(p.initial_rto, WithinAbs(3.0, 1e-12));
    CHECK_THAT(p.rto_min, WithinAbs(1.0, 1e-12));
    CHECK_THAT(p.rto_max, WithinAbs(64.0, 1e-12));
    CHECK_THAT(p.rtt_gain, WithinAbs(0.125, 1e-12));
    CHECK_THAT(p.deviation_gain, WithinAbs(0.25, 1e-12));
    CHECK_THAT(p.deviation_coefficient, WithinAbs(4.0, 1e-12));
    CHECK_THAT(p.timer_granularity, WithinAbs(0.5, 1e-12));
    CHECK_THAT(p.persistence_timeout, WithinAbs(1.0, 1e-12));
    CHECK(p.print_connection_info == false);
    CHECK(p.accelerated_open == false);
    CHECK(p.send_fin_with_data == false);
}

TEST_CASE("the Default preset is Reno with the attempts-based retransmission limit") {
    auto pr = tcp_preset("Default");
    REQUIRE(pr);
    CHECK(pr->overrides == 6);
    CHECK(pr->params.recv_buffer == 8760);
    CHECK(pr->params.recv_buffer_adjust == BufferAdjust::none);
    CHECK(pr->params.fast_retransmit);
    CHECK(pr->params.fast_recovery == FastRecovery::reno);
    CHECK(pr->params.sack == OptStatus::disabled);
    CHECK(pr->params.retrans.mode == RetransLimitMode::attempts_based);
    CHECK(pr->params.retrans.connect_interval == -1);  // "Not Applicable"
    CHECK(pr->params.retrans.data_interval == -1);
    CHECK(pr->params.flavour(false) == Flavour::reno);
}

TEST_CASE("flavour derivation covers every attribute combination") {
    TcpParams p;
    p.fast_retransmit = true;
    p.fast_recovery = FastRecovery::none;
    CHECK(p.flavour(false) == Flavour::tahoe);
    p.fast_recovery = FastRecovery::reno;
    CHECK(p.flavour(false) == Flavour::reno);
    p.fast_recovery = FastRecovery::new_reno;
    CHECK(p.flavour(false) == Flavour::new_reno);
    p.fast_retransmit = false;
    p.fast_recovery = FastRecovery::none;
    CHECK(p.flavour(false) == Flavour::basic);
    // SACK forces at least Reno, and so does a fast-recovery setting without fast retransmit.
    CHECK(p.flavour(true) == Flavour::reno);
    p.fast_recovery = FastRecovery::reno;
    std::vector<std::string> log;
    CHECK(p.flavour(false, &log) == Flavour::reno);
    CHECK(log.size() == 1);
}

TEST_CASE("presets: Tahoe, New Reno, SACK and the Windows rows") {
    auto tahoe = tcp_preset("Tahoe");
    REQUIRE(tahoe);
    CHECK(tahoe->overrides == 3);
    CHECK(tahoe->params.fast_retransmit);
    CHECK(tahoe->params.fast_recovery == FastRecovery::none);
    CHECK(tahoe->params.flavour(false) == Flavour::tahoe);
    CHECK(tahoe->params.version_flavor == "Tahoe");

    auto newreno = tcp_preset("New Reno");
    REQUIRE(newreno);
    CHECK(newreno->params.flavour(false) == Flavour::new_reno);
    // New Reno does not override the retransmission thresholds, so the intervals stay at the base.
    CHECK(newreno->params.retrans.connect_interval == 180.0);
    CHECK(newreno->params.retrans.data_interval == 480.0);

    auto sack = tcp_preset("SACK");
    REQUIRE(sack);
    CHECK(sack->params.sack == OptStatus::enabled);
    CHECK(sack->params.flavour(true) == Flavour::reno);

    auto nt = tcp_preset("NT (3.5/4.0)");
    REQUIRE(nt);
    CHECK(nt->overrides == 7);
    CHECK(nt->params.fast_retransmit == false);
    CHECK(nt->params.flavour(false) == Flavour::basic);  // no fast retransmit, no fast recovery
    CHECK(nt->params.nagle == NagleMode::enabled_rfc);
    CHECK(nt->params.recv_buffer_adjust == BufferAdjust::windows_based);
    CHECK_THAT(nt->params.rto_min, WithinAbs(0.5, 1e-12));

    auto w2k = tcp_preset("Windows 2000");
    REQUIRE(w2k);
    CHECK(w2k->overrides == 11);
    CHECK(w2k->params.recv_buffer == 16384);
    CHECK(w2k->params.dup_ack_threshold == 2);
    CHECK(w2k->params.retrans.mode == RetransLimitMode::attempts_based);
    CHECK(w2k->params.retrans.connect_attempts == 2);
    CHECK(w2k->params.retrans.data_attempts == 5);
    CHECK(w2k->params.retrans.connect_interval == -1);
    CHECK_THAT(w2k->params.max_ack_delay, WithinAbs(0.2, 1e-12));  // base default kept

    auto xp = tcp_preset("Windows XP");
    REQUIRE(xp);
    CHECK(xp->overrides == 8);
    CHECK(xp->params.slow_start_initial_count == 1);
    CHECK_THAT(xp->params.rto_min, WithinAbs(1.0, 1e-12));  // no RTO override
}

TEST_CASE("T-40: the Solaris and HP-UX presets, raw doubles outside the symbol map") {
    auto s26 = tcp_preset("Solaris 2.6");
    REQUIRE(s26);
    CHECK(s26->overrides == 12);
    CHECK_THAT(s26->params.max_ack_delay, WithinAbs(0.1, 1e-12));  // raw double, not in the map
    CHECK(s26->params.recv_buffer == 8192);
    CHECK(s26->params.recv_buffer_adjust == BufferAdjust::solaris_based);
    CHECK(s26->params.retrans.mode == RetransLimitMode::time_based);
    CHECK(s26->params.retrans.connect_attempts == -1);
    CHECK_THAT(s26->params.retrans.connect_interval, WithinAbs(240.0, 1e-12));
    CHECK_THAT(s26->params.retrans.data_interval, WithinAbs(480.0, 1e-12));
    CHECK(s26->params.window_scaling == OptStatus::passive);
    CHECK(s26->params.timestamp == OptStatus::passive);
    CHECK_THAT(s26->params.rto_max, WithinAbs(240.0, 1e-12));

    auto s27 = tcp_preset("Solaris 2.7");
    REQUIRE(s27);
    CHECK(s27->overrides == 13);
    CHECK_THAT(s27->params.max_ack_delay, WithinAbs(0.05, 1e-12));
    CHECK(s27->params.sack == OptStatus::passive);

    auto s29 = tcp_preset("Solaris 2.9");
    REQUIRE(s29);
    CHECK(s29->overrides == 14);
    CHECK(s29->params.recv_buffer == 49152);
    CHECK(s29->params.ecn == OptStatus::passive);
    CHECK_THAT(s29->params.retrans.connect_interval, WithinAbs(480.0, 1e-12));
    CHECK_THAT(s29->params.max_ack_delay, WithinAbs(0.1, 1e-12));

    auto hp = tcp_preset("HP-UX 10.x/11.x");
    REQUIRE(hp);
    CHECK(hp->overrides == 12);
    CHECK(hp->params.version_flavor == "HP-UX 10.x.11.x");  // the label carries a dot
    CHECK(hp->params.slow_start_initial_count == -1);
    CHECK(hp->params.retrans.mode == RetransLimitMode::time_based);
    CHECK_THAT(hp->params.retrans.connect_interval, WithinAbs(75.0, 1e-12));
    CHECK_THAT(hp->params.retrans.data_interval, WithinAbs(600.0, 1e-12));
}

TEST_CASE("the Full-Featured preset keeps the base buffer adjustment and logs the unknown symbol") {
    auto ff = tcp_preset("Full-Featured");
    REQUIRE(ff);
    CHECK(ff->overrides == 12);
    CHECK(ff->params.recv_buffer_adjust == BufferAdjust::none);  // "As Specified" is not in the map
    CHECK(ff->warnings.size() == 1);
    CHECK(ff->params.window_scaling == OptStatus::enabled);
    CHECK(ff->params.sack == OptStatus::enabled);
    CHECK(ff->params.ecn == OptStatus::enabled);
    CHECK(ff->params.timestamp == OptStatus::enabled);
    CHECK(ff->params.nagle == NagleMode::enabled_rfc);
    CHECK(ff->params.slow_start_initial_count == -1);
}

TEST_CASE("row overrides accept numbers, symbols and numeric strings") {
    TcpParams p;
    CHECK_FALSE(apply_tcp_attr(p, "Maximum Segment Size", process::AttrValue{std::string("Ethernet")}));
    CHECK(p.mss == 1460);
    CHECK_FALSE(apply_tcp_attr(p, "Receive Buffer", process::AttrValue{std::string("8,760")}));
    CHECK(p.recv_buffer == 8760);
    CHECK_FALSE(apply_tcp_attr(p, "Maximum ACK Delay", process::AttrValue{0.017}));
    CHECK_THAT(p.max_ack_delay, WithinAbs(0.017, 1e-12));
    CHECK_FALSE(apply_tcp_attr(p, "Timer Granularity", process::AttrValue{std::string("Not Used")}));
    CHECK(p.timer_granularity == -1.0);
    CHECK(p.granularity() == SimTime{});
    CHECK_FALSE(apply_tcp_attr(p, "Retransmission Thresholds", process::AttrValue{std::string("Time Based")}));
    CHECK(p.retrans.mode == RetransLimitMode::time_based);
    CHECK(p.retrans.data_attempts == -1);
    // An unknown symbol is reported, not applied.
    auto err = apply_tcp_attr(p, "Fast Recovery", process::AttrValue{std::string("Vegas")});
    REQUIRE(err);
    CHECK(p.fast_recovery == FastRecovery::none);
    CHECK_FALSE(tcp_preset("No Such Preset").has_value());
    CHECK(tcp_preset_names().size() == 15);
    CHECK(tcp_attr_rows().size() == 38);
}
