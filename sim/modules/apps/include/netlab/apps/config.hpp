#pragma once
// Configuration objects of the application layer: Application Config (application definitions,
// voice encoder schemes, conversation environments, MOS advantage factors), Profile Config
// (profiles) and Task Config (custom application tasks and phases), plus the simulation-wide
// registries they publish and every node reads (spec 12, 14).
//
// The definitions are held as the attribute text the configuration object carries, exactly as
// the real model does: distribution strings are parsed where they are used (DistAttr), so a
// symbolic value such as `End of Profile` keeps its meaning until the reader decides what it
// means.
#include <cstdint>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/process/module.hpp"

namespace netlab::apps {

// ---- per application type attribute sets (spec 12.1) -----------------------------------------

struct BackEndCustom {
    std::string app_name;        // empty = Not Used
    double probability = 1.0;    // Execution Probability: Always 1, 0.75, 0.5, 0.25, Never 0
};

struct DatabaseDef {
    double transaction_mix = 1.0;       // `Transaction Mix` = fraction of queries (100% default)
    std::string interarrival;           // `Transaction Interarrival Time`
    std::string size;                   // `Transaction Size` (bytes)
    BackEndCustom back_end;
};

struct EmailDef {
    std::string send_interarrival;
    std::string send_group_size = "constant (3)";
    std::string recv_interarrival;
    std::string recv_group_size = "constant (3)";
    std::string email_size = "exponential (1024)";
    BackEndCustom back_end;
};

struct FtpDef {
    double command_mix = 1.0;  // `Command Mix (Get/Total)`, fraction of GETs
    std::string inter_request;
    std::string file_size;
    BackEndCustom back_end;
};

struct HttpPageRow {
    std::string object_size = "uniform_int (500, 2000)";  // symbol `Medium Image`
    std::string number_of_objects = "constant (5)";
    std::string location = "HTTP Server";
    std::string object_group_name;  // empty = "Not Used For Stats"
    BackEndCustom back_end;
};

struct HttpDef {
    int version = 1;  // 0 = HTTP 1.0, 1 = HTTP 1.1
    int max_connections = 4;
    std::string max_idle_period = "constant (10)";
    // `Number of Pipelined Requests`: -1 = "All Inlined Objects in a Page"
    int pipelined_requests = -1;
    std::string request_size = "constant (350)";
    std::string page_interarrival;
    std::vector<HttpPageRow> pages;
    // `Initial Repeat Probability`: symbols None 0.0, Search 0.3, Browse 0.6, Research 0.9.
    // The attribute's own default is the symbol `Browse`.
    double initial_repeat_probability = 0.6;
    std::string pages_per_server = "exponential (10)";
};

struct PrintDef {
    std::string interarrival;
    std::string file_size;
};

struct RloginDef {
    std::string inter_command;
    std::string terminal_traffic;
    std::string host_traffic;
    BackEndCustom back_end;
};

struct VideoDef {
    std::string incoming_interarrival = "constant (0.1)";
    std::string outgoing_interarrival = "constant (0.1)";
    std::string incoming_frame_size = "constant (17280)";
    std::string outgoing_frame_size = "constant (17280)";
    double background_mix_percent = 0;  // `Traffic Mix`: percentage carried as background traffic
};

struct VoiceDef {
    std::string incoming_silence = "exponential (0.65)";
    std::string outgoing_silence = "exponential (0.65)";
    std::string incoming_talk = "exponential (0.352)";
    std::string outgoing_talk = "exponential (0.352)";
    std::string incoming_encoder = "G.711";
    std::string outgoing_encoder = "G.711";
    int frames_per_packet = 1;
    double background_mix_percent = 0;
    std::string signaling;        // empty = None, else "SIP" / "H.323"
    bool control_plane_only = false;
    double compression_delay = 0.02;
    double decompression_delay = 0.02;
    std::string incoming_environment = "Land phone - Quiet room";
    std::string outgoing_environment = "Land phone - Quiet room";
};

enum class TaskOrdering : std::uint8_t { SerialOrdered, SerialRandom, Concurrent };

struct CustomTaskRow {
    std::string task_name;
    double weight = 10;
};

struct CustomDef {
    std::vector<CustomTaskRow> tasks;
    TaskOrdering ordering = TaskOrdering::SerialOrdered;
    int used_tasks = -1;  // -1 = Number of Specified Tasks
    std::string transport = "tcp";
    std::int32_t port = kPortCustomTransport;
    bool reuse_across_tasks = false;
};

// One row of `Application Definitions`.
struct AppDefinition {
    std::string name;
    AppKind kind = AppKind::Custom;
    std::string symbolic_server;  // `Symbolic Server Name` / `Symbolic Destination Name`
    std::int32_t tos = 0;         // `Type of Service`
    DatabaseDef database;
    EmailDef email;
    FtpDef ftp;
    HttpDef http;
    PrintDef print;
    RloginDef rlogin;
    VideoDef video;
    VoiceDef voice;
    CustomDef custom;
};

// Default symbolic server names per kind (spec 12.1).
std::string default_symbolic_server(AppKind k);
// Expands one of the load symbols of spec 12.1 (`Low Load`, `High Load`, `Heavy Browsing`,
// `VCR Quality Video`, `PCM Quality and Silence Suppressed`, ...) into a full definition.
// Returns false when the symbol is unknown for that kind.
bool apply_app_symbol(AppDefinition& def, std::string_view symbol);
// The 16 sample rows behind the `Default` symbol of `Application Definitions` (spec 12.1).
std::vector<AppDefinition> default_application_definitions();

// ---- profiles (spec 12.2) ---------------------------------------------------------------------

enum class OperationMode : std::uint8_t { SerialRandom = 0, SerialOrdered = 1, Simultaneous = 2 };
enum class RepetitionPattern : std::uint8_t { Serial = 0, Concurrent = 1 };

struct ProfileAppRow {
    std::string name;
    std::string start_offset = "uniform (5,10)";
    std::string duration;                              // absent = End of Profile
    std::string inter_repetition_time = "exponential (300)";
    std::string repetitions;                           // absent = Unlimited
    RepetitionPattern pattern = RepetitionPattern::Serial;
};

struct ProfileDef {
    std::string name;
    std::vector<ProfileAppRow> apps;
    OperationMode mode = OperationMode::SerialOrdered;
    std::string start_time = "uniform (100,110)";
    std::string duration;                              // absent = End of Simulation
    std::string inter_repetition_time = "exponential (300)";
    std::string repetitions = "constant (0)";          // `Once at Start Time`
    RepetitionPattern pattern = RepetitionPattern::Serial;
};

// The five sample profiles behind the `Sample Profiles` symbol (spec 12.2).
std::vector<ProfileDef> sample_profiles();

// ---- custom application tasks (spec 12.3) ----------------------------------------------------

enum class ReqRespPattern : std::uint8_t { Serial = 0, Concurrent = 1 };
enum class PhaseEnd : std::uint8_t {
    FinalRequestLeavesSource = 0,
    FinalRequestArrivesAtDestination = 1,
    FinalResponseLeavesDestination = 2,
    FinalResponseArrivesAtSource = 3,
};

struct PhaseTraffic {
    std::string initialization_time = "constant (1)";  // source->dest only
    std::string request_count = "constant (1)";        // source->dest only
    std::string interrequest_time = "exponential (1.0)";
    std::string packet_size = "constant (1024)";
    std::string packets_per = "constant (1)";
    std::string interpacket_time = "constant (0)";
    std::string processing_time = "constant (0)";      // dest->source only
    std::string server_job_name;
};

struct PhaseDef {
    std::string name = "Unset";
    std::string start_after = "Application Starts";
    std::string source = "Unset";
    std::string destination = "Not Applicable";
    PhaseTraffic src_dest;
    PhaseTraffic dest_src;
    ReqRespPattern pattern = ReqRespPattern::Serial;
    PhaseEnd end_when = PhaseEnd::FinalResponseArrivesAtSource;
    double max_duration = -1;  // `Timeout Properties`: -1 = Not Used
    int timeout_action = 0;    // 0 = Skip To Next Phase, 1 = Skip To Next Task
};

struct TaskDef {
    std::string name;
    std::vector<PhaseDef> phases;
};

// The two example tasks behind the `Example Tasks` symbol (spec 12.3).
std::vector<TaskDef> example_tasks();

// ---- voice encoder schemes and MOS tables (spec 14) ------------------------------------------

struct VoiceEncoder {
    std::string name;
    std::string codec;
    double frame_size = 0.010;   // seconds
    double lookahead = 0;        // seconds
    double dsp_ratio = 1.0;
    double coding_rate = 64000;  // bits/sec
    bool silence_suppression = false;
    double ie = -1;              // -1 = unknown (flow analysis only)
    double bpl = -1;             // -1 = default
};

// `All Schemes`: the shipped encoder table (spec 14).
std::vector<VoiceEncoder> all_encoder_schemes();

struct MosPlayout {
    int mode = 0;              // 0 = fixed, 1 = adaptive
    // The playout values are milliseconds, as the model's attributes and constants are
    // (PLAYOUT_NOMINAL_DEFAULT 200, MAXIMUM 250, MINIMUM 40; Low 10 / High 80).
    double nominal = 200;
    double maximum = 250;
    double minimum = 40;
    double coefficient = 0.5;  // attribute default (the code's own default is 0.2)
    double interval = -1;      // `Buffer Sizing Interval`, -1 = Between Talkspurts
};

struct MosEnvironment {
    std::string name;
    std::string communication_system = "Conventional Wirebound";
    double r0 = 94.77;
    double is = 1.43;
    double d1 = 0.024, d2 = 0.11, d3 = 177.3;
    // `Ie` rows: `mos_init` picks the row purely by codec family - row 0 for the G.711 family,
    // row 1 for every other codec - and never looks at the row's own `Codec` label. Every
    // shipped environment carries exactly two rows, labelled `G.729` and `Default`, and both
    // hold G1 = 11, G2 = 40, G3 = 10; there is no G.711 row anywhere in the shipped table. The
    // constants 0/30/15 are the code's `MOS_DEFAULT_Ie_G711_*`, which apply only when no
    // environment is found (`mos_default_init`), and MosSession keeps them for that case.
    double g711_g1 = 11, g711_g2 = 40, g711_g3 = 10;   // Ie row 0
    double other_g1 = 11, other_g2 = 40, other_g3 = 10;  // Ie row 1
    MosPlayout playout;
};

// `All Environments`: the five shipped conversation environments (spec 14).
std::vector<MosEnvironment> all_conversation_environments();
// `Default`: the ITU-T G.107 advantage factors (spec 14).
std::vector<std::pair<std::string, double>> default_advantage_factors();

// ---- a registered TPAL service (spec 5.1) -----------------------------------------------------

struct ServiceRecord {
    std::string host;      // the server's TPAL address
    std::string protocol;  // "tcp", "udp", "ddp", ...
    std::string service;   // the application definition name
    std::int32_t port = 0;
    double popularity = kSelectionWeightDefault;
    int server_type = 0;  // 0 = standalone, 1 = LAN
    ObjId tpal_module = kInvalidObjId;
    ObjId node = kInvalidObjId;

    // Deterministic total order, independent of the order in which servers registered (which a
    // partitioned run does not reproduce; see sim/docs/spec-udp-apps.md section 5.1).
    bool operator<(const ServiceRecord& o) const;
};

// ---- the simulation-wide registries ----------------------------------------------------------

// Everything the `oms_data_def` global registries of the real model hold, plus the TPAL service
// list and TPAL address map. One instance per Network; every process model reaches it through
// the factory that created it, so there is no global state. Thread-safe: modules of different
// partitions read it concurrently.
class AppsEnv {
public:
    // registries written by the configuration objects
    void add_application(AppDefinition d);
    std::shared_ptr<const AppDefinition> application(std::string_view name) const;
    std::vector<std::string> application_names() const;  // "All Services", sorted by name

    void add_profile(ProfileDef p);
    std::shared_ptr<const ProfileDef> profile(std::string_view name) const;
    std::vector<std::string> profile_names() const;

    void add_task(TaskDef t);
    std::shared_ptr<const TaskDef> task(std::string_view name) const;

    void add_encoder(VoiceEncoder e);
    std::shared_ptr<const VoiceEncoder> encoder(std::string_view name) const;

    void add_environment(MosEnvironment e);
    std::shared_ptr<const MosEnvironment> environment(std::string_view name) const;
    void set_advantage_factor(std::string name, double value);
    double advantage_factor(std::string_view communication_system) const;

    // TPAL service list and address map
    void register_service(ServiceRecord r);
    std::vector<ServiceRecord> services() const;  // deterministic order
    std::vector<ServiceRecord> services_of(std::string_view service, std::string_view protocol) const;
    std::optional<ServiceRecord> find_service(std::string_view host, std::string_view protocol,
                                              std::string_view service) const;
    void register_address(std::string address, ObjId node, ObjId tpal_module);
    std::optional<std::pair<ObjId, ObjId>> address(std::string_view a) const;  // (node, tpal module)
    std::optional<std::string> address_of_node(ObjId node) const;

    // `duration` simulation attribute fallback (spec 7.5): set by the scenario builder.
    void set_sim_duration(double seconds) { sim_duration_ = seconds; }
    double sim_duration() const { return sim_duration_; }

    // Loads the shipped voice encoder / environment / advantage tables.
    void load_default_tables();

    // Set once the configuration objects were parsed before the run (load_configuration); the
    // configuration process models then skip their parse step, so nothing writes to the
    // registries while the simulation runs.
    void set_configured(bool v) { configured_ = v; }
    bool configured() const { return configured_; }

private:
    mutable std::mutex mu_;
    std::map<std::string, std::shared_ptr<const AppDefinition>, std::less<>> apps_;
    std::map<std::string, std::shared_ptr<const ProfileDef>, std::less<>> profiles_;
    std::map<std::string, std::shared_ptr<const TaskDef>, std::less<>> tasks_;
    std::map<std::string, std::shared_ptr<const VoiceEncoder>, std::less<>> encoders_;
    std::map<std::string, std::shared_ptr<const MosEnvironment>, std::less<>> envs_;
    std::map<std::string, double, std::less<>> advantage_;
    std::vector<ServiceRecord> services_;
    std::map<std::string, std::pair<ObjId, ObjId>, std::less<>> addresses_;
    std::map<ObjId, std::string> node_address_;
    double sim_duration_ = 1000;
    std::atomic<bool> configured_{false};
};

using EnvPtr = std::shared_ptr<AppsEnv>;

// Parses every Application Config / Profile Config / Task Config object of `net` into `env`
// before the run, and marks the registries configured. A scenario must call this: two
// partitions may process their t = 0 events in either order, so a registry that one node writes
// during the run and another node reads is not reproducible. With the registries filled up
// front the configuration process models skip their own parse step and nothing writes to them
// while the simulation runs.
void load_configuration(process::Network& net, AppsEnv& env);

// ---- configuration process models -------------------------------------------------------------

// `application_config`: two unforced states `parse` -> `parse2`, no transitions after (spec 2).
// It parses the node attributes `Application Definitions`, `Voice Encoder Schemes`,
// `Voice Conversation Environments` and `MOS Advantage Factors` into the registries.
const process::FsmDef& application_config_table();
// `profile_config`: `init1` -> `init2` -> `parse` (spec 2).
const process::FsmDef& profile_config_table();
// `task_config`: a single `init` state.
const process::FsmDef& task_config_table();

// ---- builders: write the attribute tables a configuration object parses ----------------------
//
// These write exactly the attributes the process models above read, so a test can either use
// them or write the attribute rows by hand.
ObjId add_application_config(process::Network& net, std::string node_name = "Application Config");
ObjId add_profile_config(process::Network& net, std::string node_name = "Profile Config");
ObjId add_task_config(process::Network& net, std::string node_name = "Task Config");

// `node` is the configuration node returned above (the module is its only child).
void write_application_definitions(process::Network& net, ObjId node, const std::vector<AppDefinition>& defs);
void write_voice_tables(process::Network& net, ObjId node, const std::vector<VoiceEncoder>& encoders,
                        const std::vector<MosEnvironment>& environments,
                        const std::vector<std::pair<std::string, double>>& advantage);
void write_profiles(process::Network& net, ObjId node, const std::vector<ProfileDef>& profiles);
void write_tasks(process::Network& net, ObjId node, const std::vector<TaskDef>& tasks);

// ---- node-level application attributes (spec 13) ---------------------------------------------
// `app` is the `application` module of a workstation or server node.

// `Application: Supported Profiles`: rows {Profile Name, Traffic Type}.
void write_supported_profiles(process::Network& net, ObjId app, const std::vector<std::string>& profiles);
// `Application: Supported Services`: rows {Name, Service Status, Processing Speed, Overhead,
// Selection Weight, Type of Service}. `Name` may be "All Services".
struct ServiceRow {
    std::string name;
    bool enabled = true;
    double processing_speed = kServerSpeedDefault;
    double overhead = kServerOverheadDefault;
    double selection_weight = kSelectionWeightDefault;
    std::int32_t tos = -1;  // -1 = `As Requested by Client`
};
void write_supported_services(process::Network& net, ObjId app, const std::vector<ServiceRow>& services);
// `Application: Destination Preferences`: one row {Symbolic Name, Application, Actual Name rows}.
void write_destination_preference(process::Network& net, ObjId app, std::string symbolic_name,
                                 std::string application,
                                 const std::vector<std::pair<std::string, double>>& actual_servers);
// `Application: Transport Protocol Specification`: the transport of one application type, or of
// every type when `kind` is not given.
void write_transport_protocol(process::Network& net, ObjId app, std::optional<AppKind> kind,
                              std::string protocol);

}  // namespace netlab::apps
