// The configuration objects: the shipped `Default` application definitions, the sample
// profiles, the voice encoder and MOS tables, and the attribute round trip through the
// Application Config / Profile Config / Task Config process models (spec 12, 14).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "appnet.hpp"
#include "netlab/apps/dist.hpp"

using namespace netlab;
using namespace netlab::apps;
using Catch::Matchers::WithinRel;

TEST_CASE("the Default application definitions table has the shipped 16 rows", "[config]") {
    const auto defs = default_application_definitions();
    REQUIRE(defs.size() == 16);
    auto find = [&](std::string_view n) -> const AppDefinition* {
        for (const auto& d : defs)
            if (d.name == n) return &d;
        return nullptr;
    };
    const AppDefinition* ftp = find("File Transfer (Heavy)");
    REQUIRE(ftp);
    CHECK(ftp->kind == AppKind::Ftp);
    CHECK(ftp->ftp.command_mix == 0.5);
    CHECK(ftp->ftp.inter_request == "exponential (360)");
    CHECK(ftp->ftp.file_size == "constant (50000)");
    CHECK(ftp->symbolic_server == "FTP Server");

    const AppDefinition* db = find("Database Access (Light)");
    REQUIRE(db);
    CHECK(db->database.interarrival == "exponential (30)");
    CHECK(db->database.size == "constant (16)");

    const AppDefinition* mail = find("Email (Light)");
    REQUIRE(mail);
    CHECK(mail->email.send_interarrival == "exponential (3600)");
    CHECK(mail->email.email_size == "constant (500)");

    const AppDefinition* print = find("File Print (Heavy)");
    REQUIRE(print);
    CHECK(print->print.interarrival == "exponential (360)");
    CHECK(print->print.file_size == "normal (30000, 9000000)");

    const AppDefinition* telnet = find("Telnet Session (Heavy)");
    REQUIRE(telnet);
    CHECK(telnet->rlogin.inter_command == "normal (30, 5)");
    CHECK(telnet->rlogin.terminal_traffic == "normal (60, 144)");
    CHECK(telnet->rlogin.host_traffic == "normal (25, 25)");

    const AppDefinition* vcr = find("Video Conferencing (Heavy)");
    REQUIRE(vcr);
    CHECK(vcr->video.outgoing_interarrival == "constant (0.0333)");
    CHECK(vcr->video.outgoing_frame_size == "constant (253440)");

    const AppDefinition* voice = find("Voice over IP Call (PCM Quality)");
    REQUIRE(voice);
    CHECK(voice->voice.outgoing_encoder == "G.711 (silence)");
    CHECK(voice->tos == 6);
    CHECK(voice->voice.compression_delay == 0.02);

    const AppDefinition* web = find("Web Browsing (Light HTTP1.1)");
    REQUIRE(web);
    CHECK(web->http.version == 1);
    CHECK(web->http.page_interarrival == "exponential (720)");
    REQUIRE(web->http.pages.size() == 2);
    CHECK(web->http.pages[0].object_size == "constant (500)");
    CHECK(web->http.pages[1].object_size == "uniform_int (10, 400)");
    // P1: row 1 of `Light Browsing` names only `Object Size`, so the count is the element's
    // declared default of five, not one.
    CHECK(web->http.pages[1].number_of_objects == "constant (5)");
    CHECK(web->http.request_size == "constant (350)");
    CHECK(web->http.max_connections == 4);
}

TEST_CASE("the shipped voice encoder table and MOS tables", "[config]") {
    const auto enc = all_encoder_schemes();
    auto find = [&](std::string_view n) -> const VoiceEncoder* {
        for (const auto& e : enc)
            if (e.name == n) return &e;
        return nullptr;
    };
    const VoiceEncoder* g711 = find("G.711");
    REQUIRE(g711);
    CHECK(g711->frame_size == 0.010);
    CHECK(g711->lookahead == 0);
    CHECK(g711->coding_rate == 64000);
    CHECK(g711->dsp_ratio == 1.0);
    CHECK_FALSE(g711->silence_suppression);
    CHECK(g711->bpl == 4.3);
    const VoiceEncoder* g711s = find("G.711 (silence)");
    REQUIRE(g711s);
    CHECK(g711s->silence_suppression);
    CHECK(g711s->bpl == 25.1);
    const VoiceEncoder* g729 = find("G.729 A");
    REQUIRE(g729);
    CHECK(g729->frame_size == 0.010);
    CHECK(g729->lookahead == 0.005);
    CHECK(g729->coding_rate == 8000);
    const VoiceEncoder* g723 = find("G.723.1 5.3K");
    REQUIRE(g723);
    CHECK(g723->frame_size == 0.030);
    CHECK(g723->lookahead == 0.0075);
    CHECK(g723->coding_rate == 5300);
    const VoiceEncoder* gsm = find("GSM FR");
    REQUIRE(gsm);
    CHECK(gsm->frame_size == 0.020);
    CHECK(gsm->coding_rate == 13000);

    const auto envs = all_conversation_environments();
    REQUIRE(envs.size() == 5);
    CHECK(envs[0].name == "Land phone - Quiet room");
    CHECK(envs[0].r0 == 94.77);
    CHECK(envs[0].is == 1.43);
    CHECK(envs[0].playout.mode == 0);
    CHECK(envs[2].communication_system == "Cellular Mobility in a Building");
    CHECK(envs[2].playout.mode == 1);
    CHECK(envs[4].r0 == 70.32);
    for (const auto& e : envs) {
        CHECK(e.d1 == 0.024);
        CHECK(e.d2 == 0.11);
        CHECK(e.d3 == 177.3);
    }
    const auto adv = default_advantage_factors();
    REQUIRE(adv.size() == 4);
    CHECK(adv[0] == std::pair<std::string, double>{"Conventional Wirebound", 0});
    CHECK(adv[1].second == 5);
    CHECK(adv[2].second == 10);
    CHECK(adv[3].second == 20);
}

TEST_CASE("Application Config, Profile Config and Task Config parse their attribute tables",
          "[config]") {
    testing::Scenario sc;
    const ObjId appcfg = add_application_config(sc.net());
    const ObjId profcfg = add_profile_config(sc.net());
    const ObjId taskcfg = add_task_config(sc.net());
    REQUIRE(appcfg != kInvalidObjId);
    write_application_definitions(sc.net(), appcfg, default_application_definitions());
    write_voice_tables(sc.net(), appcfg, all_encoder_schemes(), all_conversation_environments(),
                       default_advantage_factors());
    write_profiles(sc.net(), profcfg, sample_profiles());
    write_tasks(sc.net(), taskcfg, example_tasks());

    REQUIRE(sc.net().run_until(SimTime::from_seconds(1)));
    CHECK(sc.net().errors().empty());

    // every definition round-tripped through the attribute table
    CHECK(sc.env().application_names().size() == 16);
    auto web = sc.env().application("Web Browsing (Light HTTP1.1)");
    REQUIRE(web);
    CHECK(web->kind == AppKind::Http);
    CHECK(web->http.version == 1);
    REQUIRE(web->http.pages.size() == 2);
    CHECK(web->http.pages[1].object_size == "uniform_int (10, 400)");
    // the HTTP symbolic server comes from the first page row's Location (spec 7.4)
    CHECK(web->symbolic_server == "HTTP Server");

    auto voice = sc.env().application("Voice over IP Call (GSM Quality)");
    REQUIRE(voice);
    CHECK(voice->voice.outgoing_encoder == "GSM FR");
    CHECK(voice->voice.frames_per_packet == 1);
    // `Type of Service = Interactive Voice (6)` comes from the symbol row, and only the four
    // `PCM Quality ...` / `Low Quality ...` rows carry it: the GSM definition stays on the
    // Voice default `Best Effort (0)` (spec 12.1).
    CHECK(voice->tos == 0);
    auto pcm = sc.env().application("Voice over IP Call (PCM Quality)");
    REQUIRE(pcm);
    CHECK(pcm->voice.outgoing_encoder == "G.711 (silence)");
    CHECK(pcm->tos == 6);

    auto ftp = sc.env().application("File Transfer (Light)");
    REQUIRE(ftp);
    CHECK(ftp->ftp.command_mix == 0.5);
    CHECK(ftp->ftp.file_size == "constant (1000)");

    // profiles
    auto eng = sc.env().profile("Engineer");
    REQUIRE(eng);
    CHECK(eng->mode == OperationMode::Simultaneous);
    REQUIRE(eng->apps.size() == 4);
    CHECK(eng->apps[0].name == "Web Browsing (Light HTTP1.1)");
    CHECK(eng->apps[0].start_offset == "uniform (5,10)");
    CHECK(eng->repetitions == "constant (0)");
    CHECK(sc.env().profile_names().size() == 5);

    // tasks
    auto ssl = sc.env().task("ssl_handshake");
    REQUIRE(ssl);
    REQUIRE(ssl->phases.size() == 3);
    CHECK(ssl->phases[0].name == "client hello");
    CHECK(ssl->phases[0].src_dest.packet_size == "constant (4)");
    CHECK(ssl->phases[0].end_when == PhaseEnd::FinalResponseArrivesAtSource);

    // voice tables
    auto enc = sc.env().encoder("G.729 A (silence)");
    REQUIRE(enc);
    CHECK(enc->silence_suppression);
    CHECK(enc->lookahead == 0.005);
    auto env = sc.env().environment("Cell phone in SUV or sedan");
    REQUIRE(env);
    CHECK_THAT(env->r0, WithinRel(80.73, 1e-12));
    CHECK(sc.env().advantage_factor("Mobility across geographical area") == 10);
    CHECK(sc.env().advantage_factor("Hard-to-reach locations") == 20);
    CHECK(sc.env().advantage_factor("not in the table") == 0);
}

// ---- the published attribute interface ---------------------------------------------------------
// Three of the module's 25 models declare an attribute of their own in the reference's model
// files, and they are `application_config`, `profile_config` and `task_config`; a fourth,
// `gna_clsvr_mgr`, plus `simple_source`, `bursty_source` and `tpal_v3`, already carried theirs.
// Every other model is empty here *and* in the reference, so an empty list is the parity-correct
// answer and not a gap.

TEST_CASE("the three configuration models publish exactly the attribute their model file declares",
          "[config][attributes]") {
    const auto one = [](const process::FsmDef& d, std::string_view name) {
        REQUIRE(d.attributes.size() == 1);
        CHECK(d.attributes.front().name == name);
        CHECK(std::get<std::string>(d.attributes.front().default_value) == "None");
        CHECK_FALSE(d.attributes.front().doc.empty());
    };
    one(application_config_table(), "Application Definitions");
    // The reference names this one `Profile Specification` on the module and promotes it into
    // the node model as `Profile Configuration`.
    one(profile_config_table(), "Profile Specification");
    one(task_config_table(), "Task Specification");
}

TEST_CASE("a profile table written under either name is read", "[config][attributes]") {
    SECTION("the promoted name `Profile Configuration`, which this port has always written") {
        testing::Scenario sc;
        const ObjId profcfg = add_profile_config(sc.net());
        write_profiles(sc.net(), profcfg, sample_profiles());
        REQUIRE(sc.net().run_until(SimTime::from_seconds(1)));
        CHECK(sc.env().profile_names().size() == sample_profiles().size());
    }
    SECTION("the reference's own module name `Profile Specification`") {
        testing::Scenario sc;
        const ObjId profcfg = add_profile_config(sc.net());
        // The same rows, under the name the model now declares.
        auto comp = sc.net().add_compound(profcfg, "Profile Specification");
        REQUIRE(comp);
        auto row = sc.net().add_row(*comp);
        REQUIRE(row);
        sc.net().set_attr(*row, "Profile Name", process::AttrValue{std::string("p_attr")});
        sc.net().set_attr(*row, "Start Time", process::AttrValue{std::string("constant (1)")});
        REQUIRE(sc.net().run_until(SimTime::from_seconds(1)));
        auto p = sc.env().profile("p_attr");
        REQUIRE(p);
        CHECK(p->start_time == "constant (1)");
    }
}

TEST_CASE("exactly seven of the module's 25 models declare an attribute of their own",
          "[config][attributes]") {
    // The seven are the seven whose reference model file declares one; every other model's
    // string table starts at the inherited module set, so an empty list is the parity answer.
    const std::set<std::string> with_attrs = {"application_config", "profile_config", "task_config",
                                              "gna_clsvr_mgr",      "simple_source",  "bursty_source",
                                              "tpal_v3"};
    testing::Scenario sc;
    const std::vector<std::string> models = sc.net().models().names();
    REQUIRE(models.size() == 25);
    std::set<std::string> found;
    for (const std::string& name : models) {
        const process::ProcessFactory* f = sc.net().models().find(name);
        REQUIRE(f != nullptr);
        const std::unique_ptr<process::Process> p = (*f)();
        REQUIRE(p != nullptr);
        if (!p->fsm().attributes.empty()) found.insert(name);
    }
    CHECK(found == with_attrs);
}
