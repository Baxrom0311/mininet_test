#include "netlab/apps/config.hpp"

#include <algorithm>
#include <tuple>

#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::AttrValue;
using process::FsmDef;
using process::Network;
using process::ObjType;
using process::StateDef;
using process::TransitionDef;

// ---- AppsEnv ----------------------------------------------------------------------------------

bool ServiceRecord::operator<(const ServiceRecord& o) const {
    return std::tie(service, protocol, port, host, node) < std::tie(o.service, o.protocol, o.port, o.host, o.node);
}

void AppsEnv::add_application(AppDefinition d) {
    std::lock_guard g(mu_);
    const std::string name = d.name;
    apps_[name] = std::make_shared<const AppDefinition>(std::move(d));
}
std::shared_ptr<const AppDefinition> AppsEnv::application(std::string_view name) const {
    std::lock_guard g(mu_);
    auto it = apps_.find(name);
    return it == apps_.end() ? nullptr : it->second;
}
std::vector<std::string> AppsEnv::application_names() const {
    std::lock_guard g(mu_);
    std::vector<std::string> v;
    v.reserve(apps_.size());
    for (const auto& [k, _] : apps_) v.push_back(k);
    return v;
}
void AppsEnv::add_profile(ProfileDef p) {
    std::lock_guard g(mu_);
    const std::string name = p.name;
    profiles_[name] = std::make_shared<const ProfileDef>(std::move(p));
}
std::shared_ptr<const ProfileDef> AppsEnv::profile(std::string_view name) const {
    std::lock_guard g(mu_);
    auto it = profiles_.find(name);
    return it == profiles_.end() ? nullptr : it->second;
}
std::vector<std::string> AppsEnv::profile_names() const {
    std::lock_guard g(mu_);
    std::vector<std::string> v;
    for (const auto& [k, _] : profiles_) v.push_back(k);
    return v;
}
void AppsEnv::add_task(TaskDef t) {
    std::lock_guard g(mu_);
    const std::string name = t.name;
    tasks_[name] = std::make_shared<const TaskDef>(std::move(t));
}
std::shared_ptr<const TaskDef> AppsEnv::task(std::string_view name) const {
    std::lock_guard g(mu_);
    auto it = tasks_.find(name);
    return it == tasks_.end() ? nullptr : it->second;
}
void AppsEnv::add_encoder(VoiceEncoder e) {
    std::lock_guard g(mu_);
    const std::string name = e.name;
    encoders_[name] = std::make_shared<const VoiceEncoder>(std::move(e));
}
std::shared_ptr<const VoiceEncoder> AppsEnv::encoder(std::string_view name) const {
    std::lock_guard g(mu_);
    auto it = encoders_.find(name);
    return it == encoders_.end() ? nullptr : it->second;
}
void AppsEnv::add_environment(MosEnvironment e) {
    std::lock_guard g(mu_);
    const std::string name = e.name;
    envs_[name] = std::make_shared<const MosEnvironment>(std::move(e));
}
std::shared_ptr<const MosEnvironment> AppsEnv::environment(std::string_view name) const {
    std::lock_guard g(mu_);
    auto it = envs_.find(name);
    return it == envs_.end() ? nullptr : it->second;
}
void AppsEnv::set_advantage_factor(std::string name, double value) {
    std::lock_guard g(mu_);
    advantage_[std::move(name)] = value;
}
double AppsEnv::advantage_factor(std::string_view cs) const {
    std::lock_guard g(mu_);
    auto it = advantage_.find(cs);
    return it == advantage_.end() ? 0.0 : it->second;
}
void AppsEnv::register_service(ServiceRecord r) {
    std::lock_guard g(mu_);
    auto it = std::lower_bound(services_.begin(), services_.end(), r);
    if (it != services_.end() && !(r < *it)) return;  // already registered
    services_.insert(it, std::move(r));
}
std::vector<ServiceRecord> AppsEnv::services() const {
    std::lock_guard g(mu_);
    return services_;
}
std::vector<ServiceRecord> AppsEnv::services_of(std::string_view service, std::string_view protocol) const {
    std::lock_guard g(mu_);
    std::vector<ServiceRecord> v;
    for (const auto& s : services_)
        if (s.service == service && (protocol.empty() || s.protocol == protocol)) v.push_back(s);
    return v;
}
std::optional<ServiceRecord> AppsEnv::find_service(std::string_view host, std::string_view protocol,
                                                   std::string_view service) const {
    std::lock_guard g(mu_);
    for (const auto& s : services_)
        if (s.host == host && s.protocol == protocol && s.service == service) return s;
    return std::nullopt;
}
void AppsEnv::register_address(std::string a, ObjId node, ObjId tpal_module) {
    std::lock_guard g(mu_);
    addresses_[a] = {node, tpal_module};
    node_address_[node] = std::move(a);
}
std::optional<std::pair<ObjId, ObjId>> AppsEnv::address(std::string_view a) const {
    std::lock_guard g(mu_);
    auto it = addresses_.find(a);
    if (it == addresses_.end()) return std::nullopt;
    return it->second;
}
std::optional<std::string> AppsEnv::address_of_node(ObjId node) const {
    std::lock_guard g(mu_);
    auto it = node_address_.find(node);
    if (it == node_address_.end()) return std::nullopt;
    return it->second;
}
void AppsEnv::load_default_tables() {
    for (auto& e : all_encoder_schemes()) add_encoder(std::move(e));
    for (auto& e : all_conversation_environments()) add_environment(std::move(e));
    for (auto& [n, v] : default_advantage_factors()) set_advantage_factor(n, v);
}

// ---- defaults and symbols ---------------------------------------------------------------------

std::string default_symbolic_server(AppKind k) {
    switch (k) {
        case AppKind::Database: return "Database Server";
        case AppKind::Email: return "Email Server";
        case AppKind::Ftp: return "FTP Server";
        case AppKind::Http: return "HTTP Server";
        case AppKind::Print: return "Printer";
        case AppKind::RemoteLogin: return "Remote Login Server";
        case AppKind::Video: return "Video Destination";
        case AppKind::Voice: return "Voice Destination";
        case AppKind::Custom: return "";
    }
    return "";
}

namespace {
void voice_scheme(VoiceDef& v, std::string_view scheme) {
    v.incoming_encoder = std::string(scheme);
    v.outgoing_encoder = std::string(scheme);
}
}  // namespace

bool apply_app_symbol(AppDefinition& def, std::string_view sym) {
    switch (def.kind) {
        case AppKind::Database: {
            DatabaseDef& d = def.database;
            if (sym == "Low Load") {
                d = {1.0, "exponential (30)", "constant (16)", {}};
                return true;
            }
            if (sym == "Medium Load") {
                d = {1.0, "exponential (12)", "constant (512)", {}};
                return true;
            }
            if (sym == "High Load") {
                d = {1.0, "exponential (12)", "constant (32768)", {}};
                return true;
            }
            return false;
        }
        case AppKind::Email: {
            EmailDef& e = def.email;
            if (sym == "Low Load") {
                e.send_interarrival = e.recv_interarrival = "exponential (3600)";
                e.email_size = "constant (500)";
                return true;
            }
            if (sym == "Medium Load") {
                e.send_interarrival = e.recv_interarrival = "exponential (720)";
                e.email_size = "constant (1000)";
                return true;
            }
            if (sym == "High Load") {
                e.send_interarrival = e.recv_interarrival = "exponential (360)";
                e.email_size = "constant (2000)";
                return true;
            }
            return false;
        }
        case AppKind::Ftp: {
            FtpDef& f = def.ftp;
            if (sym == "Low Load") {
                f = {0.5, "exponential (3600)", "constant (1000)", {}};
                return true;
            }
            if (sym == "Medium Load") {
                f = {0.5, "exponential (720)", "constant (5000)", {}};
                return true;
            }
            if (sym == "High Load") {
                f = {0.5, "exponential (360)", "constant (50000)", {}};
                return true;
            }
            return false;
        }
        case AppKind::Print: {
            PrintDef& p = def.print;
            if (sym == "Text File") {
                p = {"exponential (90)", "normal (3000, 90000)"};
                return true;
            }
            if (sym == "B/W Images") {
                p = {"exponential (180)", "normal (10000, 1000000)"};
                return true;
            }
            if (sym == "Color Prints") {
                p = {"exponential (360)", "normal (30000, 9000000)"};
                return true;
            }
            return false;
        }
        case AppKind::RemoteLogin: {
            RloginDef& r = def.rlogin;
            if (sym == "Low Load") {
                r = {"normal (120, 10)", "normal (10, 4)", "normal (5, 2.778)", {}};
                return true;
            }
            if (sym == "Medium Load") {
                r = {"normal (60, 5)", "normal (20, 16)", "normal (10, 11.111)", {}};
                return true;
            }
            if (sym == "High Load") {
                r = {"normal (30, 5)", "normal (60, 144)", "normal (25, 25)", {}};
                return true;
            }
            return false;
        }
        case AppKind::Http: {
            HttpDef& h = def.http;
            if (sym == "HTTP 1.1") {
                h.version = 1;
                h.max_connections = 4;
                h.max_idle_period = "constant (10)";
                h.pipelined_requests = -1;
                h.request_size = "constant (350)";
                return true;
            }
            if (sym == "HTTP 1.0") {
                h.version = 0;
                h.max_idle_period = "None";
                return true;
            }
            if (sym == "Microsoft Internet Explorer 5.0") {
                h.version = 1;
                h.max_connections = 2;
                h.pipelined_requests = 1;
                return true;
            }
            if (sym == "Netscape Communicator 4.0") {
                h.version = 0;
                h.pipelined_requests = 1;
                return true;
            }
            if (sym == "Light Browsing") {
                h.version = 1;
                h.page_interarrival = "exponential (720)";
                h.pages = {HttpPageRow{"constant (500)", "constant (1)", "HTTP Server", "", {}},
                           HttpPageRow{"uniform_int (10, 400)", "constant (1)", "HTTP Server", "", {}}};
                return true;
            }
            if (sym == "Heavy Browsing") {
                h.version = 1;
                h.page_interarrival = "exponential (60)";
                h.pages = {HttpPageRow{"constant (1000)", "constant (1)", "HTTP Server", "", {}}};
                return true;
            }
            if (sym == "Searching") {
                h.version = 1;
                h.page_interarrival = "exponential (10)";
                h.pages = {HttpPageRow{"constant (1000)", "constant (1)", "HTTP Server", "", {}},
                           HttpPageRow{"constant (1000)", "constant (2)", "HTTP Server", "", {}}};
                h.initial_repeat_probability = 0.3;
                h.pages_per_server = "exponential (2)";
                return true;
            }
            if (sym == "Image Browsing") {
                h.version = 1;
                h.page_interarrival = "exponential (10)";
                h.pages = {HttpPageRow{"constant (1000)", "constant (1)", "HTTP Server", "", {}},
                           HttpPageRow{"uniform_int (2000, 10000)", "constant (7)", "HTTP Server", "", {}}};
                h.initial_repeat_probability = 0.9;
                h.pages_per_server = "exponential (20)";
                return true;
            }
            return false;
        }
        case AppKind::Video: {
            VideoDef& v = def.video;
            if (sym == "Low Resolution Video") {
                v.incoming_interarrival = v.outgoing_interarrival = "constant (0.1)";
                v.incoming_frame_size = v.outgoing_frame_size = "constant (17280)";
                return true;
            }
            if (sym == "High Resolution Video") {
                v.incoming_interarrival = v.outgoing_interarrival = "constant (0.0667)";
                v.incoming_frame_size = v.outgoing_frame_size = "constant (34560)";
                return true;
            }
            if (sym == "VCR Quality Video") {
                v.incoming_interarrival = v.outgoing_interarrival = "constant (0.0333)";
                v.incoming_frame_size = v.outgoing_frame_size = "constant (253440)";
                return true;
            }
            return false;
        }
        case AppKind::Voice: {
            VoiceDef& v = def.voice;
            if (sym == "PCM Quality Speech") {
                voice_scheme(v, "G.711");
                return true;
            }
            if (sym == "PCM Quality and Silence Suppressed") {
                voice_scheme(v, "G.711 (silence)");
                return true;
            }
            if (sym == "Low Quality Speech") {
                voice_scheme(v, "G.723.1 5.3K");
                return true;
            }
            if (sym == "Low Quality and Silence Suppressed") {
                voice_scheme(v, "G.723.1 5.3K (silence)");
                return true;
            }
            if (sym == "IP Telephony") {
                voice_scheme(v, "G.729 A");
                return true;
            }
            if (sym == "IP Telephony and Silence Suppressed") {
                voice_scheme(v, "G.729 A (silence)");
                return true;
            }
            if (sym == "GSM Quality Speech") {
                voice_scheme(v, "GSM FR");
                return true;
            }
            if (sym == "GSM Quality and Silence Suppressed") {
                voice_scheme(v, "GSM FR (silence)");
                return true;
            }
            return false;
        }
        case AppKind::Custom: return false;
    }
    return false;
}

namespace {
AppDefinition make_def(std::string name, AppKind kind) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = kind;
    d.symbolic_server = default_symbolic_server(kind);
    return d;
}
AppDefinition from_symbol(std::string name, AppKind kind, std::string_view sym) {
    AppDefinition d = make_def(std::move(name), kind);
    (void)apply_app_symbol(d, sym);
    return d;
}
}  // namespace

std::vector<AppDefinition> default_application_definitions() {
    std::vector<AppDefinition> v;
    {
        AppDefinition d = make_def("Database Access (Heavy)", AppKind::Database);
        d.database = {0.5, "exponential (12)", "constant (32768)", {}};
        v.push_back(d);
    }
    {
        AppDefinition d = make_def("Database Access (Light)", AppKind::Database);
        d.database = {0.5, "exponential (30)", "constant (16)", {}};
        v.push_back(d);
    }
    v.push_back(from_symbol("Email (Heavy)", AppKind::Email, "High Load"));
    v.push_back(from_symbol("Email (Light)", AppKind::Email, "Low Load"));
    {
        AppDefinition d = make_def("File Transfer (Heavy)", AppKind::Ftp);
        d.ftp = {0.5, "exponential (360)", "constant (50000)", {}};
        v.push_back(d);
    }
    {
        AppDefinition d = make_def("File Transfer (Light)", AppKind::Ftp);
        d.ftp = {0.5, "exponential (3600)", "constant (1000)", {}};
        v.push_back(d);
    }
    v.push_back(from_symbol("File Print (Heavy)", AppKind::Print, "Color Prints"));
    v.push_back(from_symbol("File Print (Light)", AppKind::Print, "Text File"));
    {
        AppDefinition d = make_def("Telnet Session (Heavy)", AppKind::RemoteLogin);
        d.rlogin = {"normal (30, 5)", "normal (60, 144)", "normal (25, 25)", {}};
        v.push_back(d);
    }
    v.push_back(from_symbol("Telnet Session (Light)", AppKind::RemoteLogin, "Low Load"));
    v.push_back(from_symbol("Video Conferencing (Heavy)", AppKind::Video, "VCR Quality Video"));
    v.push_back(from_symbol("Video Conferencing (Light)", AppKind::Video, "Low Resolution Video"));
    {
        AppDefinition d = from_symbol("Voice over IP Call (PCM Quality)", AppKind::Voice,
                                      "PCM Quality and Silence Suppressed");
        d.tos = 6;  // Interactive Voice (6)
        v.push_back(d);
    }
    {
        AppDefinition d = from_symbol("Voice over IP Call (GSM Quality)", AppKind::Voice, "GSM Quality Speech");
        d.tos = 6;
        v.push_back(d);
    }
    v.push_back(from_symbol("Web Browsing (Heavy HTTP1.1)", AppKind::Http, "Heavy Browsing"));
    v.push_back(from_symbol("Web Browsing (Light HTTP1.1)", AppKind::Http, "Light Browsing"));
    return v;
}

std::vector<ProfileDef> sample_profiles() {
    auto row = [](std::string name) {
        ProfileAppRow r;
        r.name = std::move(name);
        return r;
    };
    auto prof = [&](std::string name, std::vector<std::string> apps) {
        ProfileDef p;
        p.name = std::move(name);
        p.mode = OperationMode::Simultaneous;
        for (auto& a : apps) p.apps.push_back(row(std::move(a)));
        return p;
    };
    return {prof("Engineer", {"Web Browsing (Light HTTP1.1)", "Email (Light)", "Telnet Session (Light)",
                              "File Transfer (Light)"}),
            prof("Researcher", {"Web Browsing (Heavy HTTP1.1)", "Email (Light)"}),
            prof("E-commerce Customer", {"Web Browsing (Heavy HTTP1.1)"}),
            prof("Sales Person", {"Database Access (Light)", "Email (Light)", "Web Browsing (Light HTTP1.1)",
                                  "File Print (Light)"}),
            prof("Multimedia User", {"Voice over IP Call (PCM Quality)", "Video Conferencing (Light)"})};
}

std::vector<TaskDef> example_tasks() {
    auto phase = [](std::string name, std::string src, std::string dst) {
        PhaseDef p;
        p.name = std::move(name);
        p.source = std::move(src);
        p.destination = std::move(dst);
        p.src_dest.initialization_time = "constant (0)";
        p.src_dest.packet_size = "constant (4)";
        p.dest_src.packet_size = "constant (4)";
        p.src_dest.interpacket_time = "constant (0)";
        p.dest_src.interpacket_time = "constant (0)";
        return p;
    };
    TaskDef h;
    h.name = "ssl_handshake";
    h.phases = {phase("client hello", "Originating Source", "Server"),
                phase("server hello", "Previous Destination", "Previous Source"),
                phase("key exchange", "Previous Destination", "Previous Source")};
    TaskDef a;
    a.name = "ssl_client_authenticate";
    a.phases = {phase("certificate request", "Originating Source", "Server"),
                phase("certificate", "Previous Destination", "Previous Source")};
    return {h, a};
}

std::vector<VoiceEncoder> all_encoder_schemes() {
    std::vector<VoiceEncoder> v;
    auto add = [&](std::string name, std::string codec, double frame, double look, double rate, bool silence) {
        VoiceEncoder e;
        e.name = std::move(name);
        e.codec = std::move(codec);
        e.frame_size = frame;
        e.lookahead = look;
        e.coding_rate = rate;
        e.silence_suppression = silence;
        if (e.name == "G.711") e.bpl = 4.3;
        if (e.name == "G.711 (silence)") e.bpl = 25.1;
        v.push_back(std::move(e));
    };
    auto pair = [&](const std::string& name, const std::string& codec, double frame, double look, double rate) {
        add(name, codec, frame, look, rate, false);
        add(name + " (silence)", codec, frame, look, rate, true);
    };
    pair("G.711", "PCM", 0.010, 0, 64000);
    pair("G.711 App.I", "PCM", 0.010, 0, 64000);
    pair("G.729 A", "CS-ACELP", 0.010, 0.005, 8000);
    pair("G.723.1 5.3K", "ACELP", 0.030, 0.0075, 5300);
    pair("G.723.1 6.3K", "MP-MLQ", 0.030, 0.0075, 6300);
    pair("GSM FR", "RPE-LTP", 0.020, 0, 13000);
    pair("GSM EFR", "ACELP", 0.020, 0, 12200);
    pair("GSM HR", "VSELP", 0.020, 0, 8000);
    pair("G.726 16K", "ADPCM", 0.010, 0, 16000);
    pair("G.726 24K", "ADPCM", 0.010, 0, 24000);
    pair("G.726 32K", "ADPCM", 0.010, 0, 32000);
    pair("G.726 40K", "ADPCM", 0.010, 0, 40000);
    pair("G.728 12.8K", "LD-CELP", 0.010, 0, 12800);
    pair("G.728 16K", "LD-CELP", 0.010, 0, 16000);
    pair("IS-641", "ACELP", 0.020, 0, 7400);
    return v;
}

std::vector<MosEnvironment> all_conversation_environments() {
    std::vector<MosEnvironment> v;
    auto add = [&](std::string name, std::string cs, double r0, double is, int mode) {
        MosEnvironment e;
        e.name = std::move(name);
        e.communication_system = std::move(cs);
        e.r0 = r0;
        e.is = is;
        e.playout.mode = mode;
        v.push_back(std::move(e));
    };
    add("Land phone - Quiet room", "Conventional Wirebound", 94.77, 1.43, 0);
    add("Land phone - Noisy room", "Conventional Wirebound", 90.74, 5.67, 0);
    add("Cell phone in building", "Cellular Mobility in a Building", 85.91, 2.32, 1);
    add("Cell phone in SUV or sedan", "Mobility across geographical area", 80.73, 3.24, 1);
    add("Cell phone in convertible", "Mobility across geographical area", 70.32, 4.87, 1);
    return v;
}

std::vector<std::pair<std::string, double>> default_advantage_factors() {
    return {{"Conventional Wirebound", 0},
            {"Cellular Mobility in a Building", 5},
            {"Mobility across geographical area", 10},
            {"Hard-to-reach locations", 20}};
}

// ---- attribute reading helpers ---------------------------------------------------------------

namespace {
std::string rstr(ObjId o, std::string_view n, std::string def = {}) {
    if (auto v = kp::op_ima_obj_attr_get_str(o, n)) return *v;
    return def;
}
double rdbl(ObjId o, std::string_view n, double def) {
    if (auto v = kp::op_ima_obj_attr_get_dbl(o, n)) return *v;
    return def;
}
int rint(ObjId o, std::string_view n, int def) {
    if (auto v = kp::op_ima_obj_attr_get_int32(o, n)) return static_cast<int>(*v);
    return def;
}
bool rbool(ObjId o, std::string_view n, bool def) {
    if (auto v = kp::op_ima_obj_attr_get_toggle(o, n)) return *v;
    return def;
}
// Rows of a compound attribute `name` of `owner`.
std::vector<ObjId> rows(ObjId owner, std::string_view name) {
    std::vector<ObjId> v;
    auto comp = kp::op_ima_obj_attr_get_objid(owner, name);
    if (!comp) return v;
    auto n = kp::op_topo_child_count(*comp, ObjType::Generic);
    if (!n) return v;
    for (int i = 0; i < *n; ++i)
        if (auto c = kp::op_topo_child(*comp, ObjType::Generic, i)) v.push_back(*c);
    return v;
}
void read_backend(ObjId row, std::string_view prefix, BackEndCustom& b) {
    b.app_name = rstr(row, std::string(prefix) + "Back-End Custom Application");
    b.probability = rdbl(row, std::string(prefix) + "Back-End Execution Probability", 1.0);
}
PhaseTraffic read_traffic(ObjId row, const std::string& prefix, const PhaseTraffic& def) {
    PhaseTraffic t = def;
    t.initialization_time = rstr(row, prefix + "Initialization Time", t.initialization_time);
    t.request_count = rstr(row, prefix + "Request Count", t.request_count);
    t.interrequest_time = rstr(row, prefix + "Interrequest Time", t.interrequest_time);
    t.packet_size = rstr(row, prefix + "Packet Size", t.packet_size);
    t.packets_per = rstr(row, prefix + "Packets Per", t.packets_per);
    t.interpacket_time = rstr(row, prefix + "Interpacket Time", t.interpacket_time);
    t.processing_time = rstr(row, prefix + "Request Processing Time", t.processing_time);
    t.server_job_name = rstr(row, prefix + "Server Job Name", t.server_job_name);
    return t;
}
}  // namespace

// ---- application_config -----------------------------------------------------------------------

namespace {

AppDefinition parse_application_row(ObjId row) {
    AppDefinition d;
    d.name = rstr(row, "Name");
    const std::string kind = rstr(row, "Description");
    if (auto k = app_kind_from(kind)) d.kind = *k;
    d.symbolic_server = default_symbolic_server(d.kind);
    const std::string sym = rstr(row, "Symbol");
    if (!sym.empty()) (void)apply_app_symbol(d, sym);
    d.tos = static_cast<std::int32_t>(rint(row, "Type of Service", 0));
    d.symbolic_server = rstr(row, "Symbolic Server Name", d.symbolic_server);
    switch (d.kind) {
        case AppKind::Database: {
            DatabaseDef& x = d.database;
            x.transaction_mix = rdbl(row, "Transaction Mix", x.transaction_mix);
            x.interarrival = rstr(row, "Transaction Interarrival Time", x.interarrival);
            x.size = rstr(row, "Transaction Size", x.size);
            read_backend(row, "", x.back_end);
            break;
        }
        case AppKind::Email: {
            EmailDef& x = d.email;
            x.send_interarrival = rstr(row, "Send Interarrival Time", x.send_interarrival);
            x.send_group_size = rstr(row, "Send Group Size", x.send_group_size);
            x.recv_interarrival = rstr(row, "Receive Interarrival Time", x.recv_interarrival);
            x.recv_group_size = rstr(row, "Receive Group Size", x.recv_group_size);
            x.email_size = rstr(row, "E-Mail Size", x.email_size);
            read_backend(row, "", x.back_end);
            break;
        }
        case AppKind::Ftp: {
            FtpDef& x = d.ftp;
            x.command_mix = rdbl(row, "Command Mix (Get/Total)", x.command_mix);
            x.inter_request = rstr(row, "Inter-Request Time", x.inter_request);
            x.file_size = rstr(row, "File Size", x.file_size);
            read_backend(row, "", x.back_end);
            break;
        }
        case AppKind::Http: {
            HttpDef& x = d.http;
            x.version = rint(row, "HTTP Version", x.version);
            x.max_connections = rint(row, "Max Connections", x.max_connections);
            x.max_idle_period = rstr(row, "Max Idle Period", x.max_idle_period);
            x.pipelined_requests = rint(row, "Number of Pipelined Requests", x.pipelined_requests);
            x.request_size = rstr(row, "Request Size", x.request_size);
            x.page_interarrival = rstr(row, "Page Interarrival Time", x.page_interarrival);
            x.initial_repeat_probability = rdbl(row, "Initial Repeat Probability", x.initial_repeat_probability);
            x.pages_per_server = rstr(row, "Pages Per Server", x.pages_per_server);
            const auto page_rows = rows(row, "Page Properties");
            if (!page_rows.empty()) {
                x.pages.clear();
                for (ObjId p : page_rows) {
                    HttpPageRow r;
                    r.object_size = rstr(p, "Object Size", r.object_size);
                    r.number_of_objects = rstr(p, "Number of Objects", r.number_of_objects);
                    r.location = rstr(p, "Location", r.location);
                    r.object_group_name = rstr(p, "Object Group Name");
                    read_backend(p, "", r.back_end);
                    x.pages.push_back(std::move(r));
                }
            }
            if (!x.pages.empty()) d.symbolic_server = x.pages.front().location;
            break;
        }
        case AppKind::Print: {
            PrintDef& x = d.print;
            x.interarrival = rstr(row, "Print Interarrival Time", x.interarrival);
            x.file_size = rstr(row, "File Size", x.file_size);
            d.symbolic_server = rstr(row, "Symbolic Printer Name", d.symbolic_server);
            break;
        }
        case AppKind::RemoteLogin: {
            RloginDef& x = d.rlogin;
            x.inter_command = rstr(row, "Inter-Command Time", x.inter_command);
            x.terminal_traffic = rstr(row, "Terminal Traffic", x.terminal_traffic);
            x.host_traffic = rstr(row, "Host Traffic", x.host_traffic);
            read_backend(row, "", x.back_end);
            break;
        }
        case AppKind::Video: {
            VideoDef& x = d.video;
            x.incoming_interarrival = rstr(row, "Incoming Stream Interarrival Time", x.incoming_interarrival);
            x.outgoing_interarrival = rstr(row, "Outgoing Stream Interarrival Time", x.outgoing_interarrival);
            x.incoming_frame_size = rstr(row, "Incoming Stream Frame Size", x.incoming_frame_size);
            x.outgoing_frame_size = rstr(row, "Outgoing Stream Frame Size", x.outgoing_frame_size);
            x.background_mix_percent = rdbl(row, "Traffic Mix", x.background_mix_percent);
            d.symbolic_server = rstr(row, "Symbolic Destination Name", d.symbolic_server);
            break;
        }
        case AppKind::Voice: {
            VoiceDef& x = d.voice;
            x.incoming_silence = rstr(row, "Incoming Silence Length", x.incoming_silence);
            x.outgoing_silence = rstr(row, "Outgoing Silence Length", x.outgoing_silence);
            x.incoming_talk = rstr(row, "Incoming Talk Spurt Length", x.incoming_talk);
            x.outgoing_talk = rstr(row, "Outgoing Talk Spurt Length", x.outgoing_talk);
            x.incoming_encoder = rstr(row, "Incoming Encoder Scheme", x.incoming_encoder);
            x.outgoing_encoder = rstr(row, "Outgoing Encoder Scheme", x.outgoing_encoder);
            x.frames_per_packet = rint(row, "Voice Frames per Packet", x.frames_per_packet);
            x.background_mix_percent = rdbl(row, "Traffic Mix", x.background_mix_percent);
            x.signaling = rstr(row, "Signaling", x.signaling);
            x.control_plane_only = rbool(row, "Control Plane Only", x.control_plane_only);
            x.compression_delay = rdbl(row, "Compression Delay", x.compression_delay);
            x.decompression_delay = rdbl(row, "Decompression Delay", x.decompression_delay);
            x.incoming_environment = rstr(row, "Incoming Conversation Environment", x.incoming_environment);
            x.outgoing_environment = rstr(row, "Outgoing Conversation Environment", x.outgoing_environment);
            d.symbolic_server = rstr(row, "Symbolic Destination Name", d.symbolic_server);
            break;
        }
        case AppKind::Custom: {
            CustomDef& x = d.custom;
            const std::string ordering = rstr(row, "Task Ordering", "Serial (Ordered)");
            x.ordering = ordering == "Serial (Random)" ? TaskOrdering::SerialRandom
                         : ordering == "Concurrent"    ? TaskOrdering::Concurrent
                                                       : TaskOrdering::SerialOrdered;
            x.used_tasks = rint(row, "Number Of Used Tasks", x.used_tasks);
            x.transport = rstr(row, "Transport Protocol", x.transport);
            x.port = static_cast<std::int32_t>(rint(row, "Transport Port", x.port));
            x.reuse_across_tasks = rstr(row, "Connection Policy") == "Reuse Across Tasks";
            for (ObjId t : rows(row, "Task Description")) {
                CustomTaskRow r;
                r.task_name = rstr(t, "Task Name");
                r.weight = rdbl(t, "Task Weight", 10);
                x.tasks.push_back(std::move(r));
            }
            break;
        }
    }
    return d;
}

class ApplicationConfig final : public process::Process {
public:
    explicit ApplicationConfig(EnvPtr env) : env_(std::move(env)) {}
    const FsmDef& fsm() const override { return application_config_table(); }
    void bind(process::Binder& b) override {
        b.exec("parse", &ApplicationConfig::parse);
        b.exec("parse2", &ApplicationConfig::parse2);
    }

private:
    void parse() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        if (self == kInvalidObjId) return;
        for (ObjId row : rows(self, "Application Definitions")) {
            AppDefinition d = parse_application_row(row);
            if (!d.name.empty()) env_->add_application(std::move(d));
        }
    }
    void parse2() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        if (self == kInvalidObjId) return;
        for (ObjId row : rows(self, "Voice Encoder Schemes")) {
            VoiceEncoder e;
            e.name = rstr(row, "Name");
            if (e.name.empty()) continue;
            e.codec = rstr(row, "Codec Type");
            e.frame_size = rdbl(row, "Frame Size", 0.010);
            e.lookahead = rdbl(row, "Lookahead Size", 0);
            e.dsp_ratio = rdbl(row, "DSP Processing Ratio", 1.0);
            e.coding_rate = rdbl(row, "Coding Rate", 64000);
            e.silence_suppression = rbool(row, "Speech Activity Detection", false);
            e.ie = rdbl(row, "Equipment Impairment Factor (Ie)", -1);
            e.bpl = rdbl(row, "Packet Loss Robustness Factor (Bpl)", -1);
            env_->add_encoder(std::move(e));
        }
        for (ObjId row : rows(self, "Voice Conversation Environments")) {
            MosEnvironment e;
            e.name = rstr(row, "Name");
            if (e.name.empty()) continue;
            e.communication_system = rstr(row, "Communication System", e.communication_system);
            e.r0 = rdbl(row, "R0", e.r0);
            e.is = rdbl(row, "Is", e.is);
            e.d1 = rdbl(row, "D1", e.d1);
            e.d2 = rdbl(row, "D2", e.d2);
            e.d3 = rdbl(row, "D3", e.d3);
            e.g711_g1 = rdbl(row, "G711 G1", e.g711_g1);
            e.g711_g2 = rdbl(row, "G711 G2", e.g711_g2);
            e.g711_g3 = rdbl(row, "G711 G3", e.g711_g3);
            e.other_g1 = rdbl(row, "Other G1", e.other_g1);
            e.other_g2 = rdbl(row, "Other G2", e.other_g2);
            e.other_g3 = rdbl(row, "Other G3", e.other_g3);
            e.playout.mode = rint(row, "Playout Mode", e.playout.mode);
            e.playout.nominal = rdbl(row, "Playout Nominal Value", e.playout.nominal);
            e.playout.maximum = rdbl(row, "Playout Maximum Value", e.playout.maximum);
            e.playout.minimum = rdbl(row, "Playout Minimum Value", e.playout.minimum);
            e.playout.coefficient = rdbl(row, "Sliding Mean Coefficient", e.playout.coefficient);
            e.playout.interval = rdbl(row, "Buffer Sizing Interval", e.playout.interval);
            env_->add_environment(std::move(e));
        }
        for (ObjId row : rows(self, "MOS Advantage Factors")) {
            const std::string cs = rstr(row, "Communication System");
            if (!cs.empty()) env_->set_advantage_factor(cs, rdbl(row, "Value", 0));
        }
    }

    EnvPtr env_;
};

class ProfileConfig final : public process::Process {
public:
    explicit ProfileConfig(EnvPtr env) : env_(std::move(env)) {}
    const FsmDef& fsm() const override { return profile_config_table(); }
    void bind(process::Binder& b) override { b.exec("parse", &ProfileConfig::parse); }

private:
    void parse() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        if (self == kInvalidObjId) return;
        for (ObjId row : rows(self, "Profile Configuration")) {
            ProfileDef p;
            p.name = rstr(row, "Profile Name");
            if (p.name.empty() || p.name == "Enter Profile Name...") continue;
            const std::string mode = rstr(row, "Operation Mode", "Serial (Ordered)");
            p.mode = mode == "Serial (Random)" ? OperationMode::SerialRandom
                     : mode == "Simultaneous"  ? OperationMode::Simultaneous
                                               : OperationMode::SerialOrdered;
            p.start_time = rstr(row, "Start Time", p.start_time);
            p.duration = rstr(row, "Duration", p.duration);
            p.inter_repetition_time = rstr(row, "Inter-repetition Time", p.inter_repetition_time);
            p.repetitions = rstr(row, "Number of Repetitions", p.repetitions);
            p.pattern = rstr(row, "Repetition Pattern") == "Concurrent" ? RepetitionPattern::Concurrent
                                                                       : RepetitionPattern::Serial;
            for (ObjId a : rows(row, "Applications")) {
                ProfileAppRow r;
                r.name = rstr(a, "Name");
                if (r.name.empty() || r.name == "Enter Application Name...") continue;
                r.start_offset = rstr(a, "Start Time Offset", r.start_offset);
                r.duration = rstr(a, "Duration", r.duration);
                r.inter_repetition_time = rstr(a, "Inter-repetition Time", r.inter_repetition_time);
                r.repetitions = rstr(a, "Number of Repetitions", r.repetitions);
                r.pattern = rstr(a, "Repetition Pattern") == "Concurrent" ? RepetitionPattern::Concurrent
                                                                         : RepetitionPattern::Serial;
                p.apps.push_back(std::move(r));
            }
            env_->add_profile(std::move(p));
        }
    }
    EnvPtr env_;
};

class TaskConfig final : public process::Process {
public:
    explicit TaskConfig(EnvPtr env) : env_(std::move(env)) {}
    const FsmDef& fsm() const override { return task_config_table(); }
    void bind(process::Binder& b) override { b.exec("init", &TaskConfig::parse); }

private:
    void parse() {
        const ObjId self = kp::op_id_self().value_or(kInvalidObjId);
        if (self == kInvalidObjId) return;
        for (ObjId row : rows(self, "Task Specification")) {
            TaskDef t;
            t.name = rstr(row, "Task Name");
            if (t.name.empty()) continue;
            for (ObjId ph : rows(row, "Manual Configuration")) {
                PhaseDef p;
                p.name = rstr(ph, "Phase Name", p.name);
                p.start_after = rstr(ph, "Start Phase After", p.start_after);
                p.source = rstr(ph, "Source", p.source);
                p.destination = rstr(ph, "Destination", p.destination);
                p.src_dest = read_traffic(ph, "Source->Dest ", p.src_dest);
                p.dest_src = read_traffic(ph, "Dest->Source ", p.dest_src);
                p.pattern = rstr(ph, "REQ/RESP Pattern").find("Concurrent") != std::string::npos
                                ? ReqRespPattern::Concurrent
                                : ReqRespPattern::Serial;
                const std::string end = rstr(ph, "End Phase When");
                if (end == "Final Request Leaves Source") p.end_when = PhaseEnd::FinalRequestLeavesSource;
                else if (end == "Final Request Arrives at Destination") p.end_when = PhaseEnd::FinalRequestArrivesAtDestination;
                else if (end == "Final Response Leaves Destination") p.end_when = PhaseEnd::FinalResponseLeavesDestination;
                p.max_duration = rdbl(ph, "Max Phase Duration", -1);
                p.timeout_action = rstr(ph, "Timeout Action") == "Skip To Next Task" ? 1 : 0;
                t.phases.push_back(std::move(p));
            }
            env_->add_task(std::move(t));
        }
    }
    EnvPtr env_;
};

}  // namespace

const FsmDef& application_config_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "application_config";
        d.initial = "parse";
        // `parse` is forced so that both parse executives run during the begsim interrupt; the
        // real model's two states are both unforced and it relies on OPNET entering the second
        // one in the same invocation chain (there is no transition out of `parse2`).
        d.states = {StateDef{"parse", true, "parse", "", "parse the application definitions"},
                    StateDef{"parse2", false, "parse2", "", "parse the voice and MOS tables"}};
        d.transitions = {TransitionDef{"parse", "parse2", "default", "", "tr_0"}};
        d.intrpts.begsim = true;
        d.attributes = {process::AttrDef{"Application Definitions", AttrValue{std::int64_t{0}}, "", "", {}}};
        return d;
    }();
    return def;
}

const FsmDef& profile_config_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "profile_config";
        d.initial = "init1";
        d.states = {StateDef{"init1", true, "", "", ""}, StateDef{"init2", true, "", "", ""},
                    StateDef{"parse", false, "parse", "", "parse the profile configuration"}};
        d.transitions = {TransitionDef{"init1", "init2", "default", "", "tr_0"},
                         TransitionDef{"init2", "parse", "default", "", "tr_1"}};
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

const FsmDef& task_config_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "task_config";
        d.initial = "init";
        d.states = {StateDef{"init", false, "init", "", "parse the task specification"}};
        d.transitions = {};
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

// ---- builders ---------------------------------------------------------------------------------

namespace {
ObjId add_config_node(Network& net, std::string node_name, const char* model) {
    auto node = net.add_node(std::move(node_name));
    if (!node) return kInvalidObjId;
    process::ModuleAttrs a;
    a.process_model = model;
    auto mod = net.add_module(*node, "config", process::ModuleKind::Processor, a);
    return mod ? *mod : kInvalidObjId;
}
void set(Network& net, ObjId o, std::string_view n, std::string v) { net.set_attr(o, n, AttrValue{std::move(v)}); }
void set(Network& net, ObjId o, std::string_view n, double v) { net.set_attr(o, n, AttrValue{v}); }
void set(Network& net, ObjId o, std::string_view n, int v) { net.set_attr(o, n, AttrValue{std::int64_t{v}}); }
void write_backend(Network& net, ObjId row, const BackEndCustom& b) {
    if (b.app_name.empty()) return;
    set(net, row, "Back-End Custom Application", b.app_name);
    set(net, row, "Back-End Execution Probability", b.probability);
}
void write_traffic(Network& net, ObjId row, const std::string& prefix, const PhaseTraffic& t) {
    set(net, row, prefix + "Initialization Time", t.initialization_time);
    set(net, row, prefix + "Request Count", t.request_count);
    set(net, row, prefix + "Interrequest Time", t.interrequest_time);
    set(net, row, prefix + "Packet Size", t.packet_size);
    set(net, row, prefix + "Packets Per", t.packets_per);
    set(net, row, prefix + "Interpacket Time", t.interpacket_time);
    set(net, row, prefix + "Request Processing Time", t.processing_time);
    set(net, row, prefix + "Server Job Name", t.server_job_name);
}
}  // namespace

ObjId add_application_config(Network& net, std::string node_name) {
    return add_config_node(net, std::move(node_name), "application_config");
}
ObjId add_profile_config(Network& net, std::string node_name) {
    return add_config_node(net, std::move(node_name), "profile_config");
}
ObjId add_task_config(Network& net, std::string node_name) {
    return add_config_node(net, std::move(node_name), "task_config");
}

void write_application_definitions(Network& net, ObjId node, const std::vector<AppDefinition>& defs) {
    auto comp = net.add_compound(node, "Application Definitions");
    if (!comp) return;
    for (const AppDefinition& d : defs) {
        auto row = net.add_row(*comp);
        if (!row) return;
        const ObjId r = *row;
        set(net, r, "Name", d.name);
        set(net, r, "Description", std::string(to_string(d.kind)));
        set(net, r, "Type of Service", static_cast<int>(d.tos));
        set(net, r, "Symbolic Server Name", d.symbolic_server);
        switch (d.kind) {
            case AppKind::Database:
                set(net, r, "Transaction Mix", d.database.transaction_mix);
                set(net, r, "Transaction Interarrival Time", d.database.interarrival);
                set(net, r, "Transaction Size", d.database.size);
                write_backend(net, r, d.database.back_end);
                break;
            case AppKind::Email:
                set(net, r, "Send Interarrival Time", d.email.send_interarrival);
                set(net, r, "Send Group Size", d.email.send_group_size);
                set(net, r, "Receive Interarrival Time", d.email.recv_interarrival);
                set(net, r, "Receive Group Size", d.email.recv_group_size);
                set(net, r, "E-Mail Size", d.email.email_size);
                write_backend(net, r, d.email.back_end);
                break;
            case AppKind::Ftp:
                set(net, r, "Command Mix (Get/Total)", d.ftp.command_mix);
                set(net, r, "Inter-Request Time", d.ftp.inter_request);
                set(net, r, "File Size", d.ftp.file_size);
                write_backend(net, r, d.ftp.back_end);
                break;
            case AppKind::Http: {
                set(net, r, "HTTP Version", d.http.version);
                set(net, r, "Max Connections", d.http.max_connections);
                set(net, r, "Max Idle Period", d.http.max_idle_period);
                set(net, r, "Number of Pipelined Requests", d.http.pipelined_requests);
                set(net, r, "Request Size", d.http.request_size);
                set(net, r, "Page Interarrival Time", d.http.page_interarrival);
                set(net, r, "Initial Repeat Probability", d.http.initial_repeat_probability);
                set(net, r, "Pages Per Server", d.http.pages_per_server);
                auto pages = net.add_compound(r, "Page Properties");
                if (!pages) break;
                for (const HttpPageRow& p : d.http.pages) {
                    auto pr = net.add_row(*pages);
                    if (!pr) break;
                    set(net, *pr, "Object Size", p.object_size);
                    set(net, *pr, "Number of Objects", p.number_of_objects);
                    set(net, *pr, "Location", p.location);
                    set(net, *pr, "Object Group Name", p.object_group_name);
                    write_backend(net, *pr, p.back_end);
                }
                break;
            }
            case AppKind::Print:
                set(net, r, "Print Interarrival Time", d.print.interarrival);
                set(net, r, "File Size", d.print.file_size);
                set(net, r, "Symbolic Printer Name", d.symbolic_server);
                break;
            case AppKind::RemoteLogin:
                set(net, r, "Inter-Command Time", d.rlogin.inter_command);
                set(net, r, "Terminal Traffic", d.rlogin.terminal_traffic);
                set(net, r, "Host Traffic", d.rlogin.host_traffic);
                write_backend(net, r, d.rlogin.back_end);
                break;
            case AppKind::Video:
                set(net, r, "Incoming Stream Interarrival Time", d.video.incoming_interarrival);
                set(net, r, "Outgoing Stream Interarrival Time", d.video.outgoing_interarrival);
                set(net, r, "Incoming Stream Frame Size", d.video.incoming_frame_size);
                set(net, r, "Outgoing Stream Frame Size", d.video.outgoing_frame_size);
                set(net, r, "Traffic Mix", d.video.background_mix_percent);
                set(net, r, "Symbolic Destination Name", d.symbolic_server);
                break;
            case AppKind::Voice:
                set(net, r, "Incoming Silence Length", d.voice.incoming_silence);
                set(net, r, "Outgoing Silence Length", d.voice.outgoing_silence);
                set(net, r, "Incoming Talk Spurt Length", d.voice.incoming_talk);
                set(net, r, "Outgoing Talk Spurt Length", d.voice.outgoing_talk);
                set(net, r, "Incoming Encoder Scheme", d.voice.incoming_encoder);
                set(net, r, "Outgoing Encoder Scheme", d.voice.outgoing_encoder);
                set(net, r, "Voice Frames per Packet", d.voice.frames_per_packet);
                set(net, r, "Traffic Mix", d.voice.background_mix_percent);
                set(net, r, "Signaling", d.voice.signaling);
                set(net, r, "Control Plane Only", d.voice.control_plane_only ? 1 : 0);
                set(net, r, "Compression Delay", d.voice.compression_delay);
                set(net, r, "Decompression Delay", d.voice.decompression_delay);
                set(net, r, "Incoming Conversation Environment", d.voice.incoming_environment);
                set(net, r, "Outgoing Conversation Environment", d.voice.outgoing_environment);
                set(net, r, "Symbolic Destination Name", d.symbolic_server);
                break;
            case AppKind::Custom: {
                set(net, r, "Task Ordering",
                    std::string(d.custom.ordering == TaskOrdering::SerialRandom ? "Serial (Random)"
                                : d.custom.ordering == TaskOrdering::Concurrent ? "Concurrent"
                                                                                : "Serial (Ordered)"));
                set(net, r, "Number Of Used Tasks", d.custom.used_tasks);
                set(net, r, "Transport Protocol", d.custom.transport);
                set(net, r, "Transport Port", static_cast<int>(d.custom.port));
                set(net, r, "Connection Policy",
                    std::string(d.custom.reuse_across_tasks ? "Reuse Across Tasks" : "Refresh After Application"));
                auto tasks = net.add_compound(r, "Task Description");
                if (!tasks) break;
                for (const CustomTaskRow& t : d.custom.tasks) {
                    auto tr = net.add_row(*tasks);
                    if (!tr) break;
                    set(net, *tr, "Task Name", t.task_name);
                    set(net, *tr, "Task Weight", t.weight);
                }
                break;
            }
        }
    }
}

void write_voice_tables(Network& net, ObjId node, const std::vector<VoiceEncoder>& encoders,
                        const std::vector<MosEnvironment>& environments,
                        const std::vector<std::pair<std::string, double>>& advantage) {
    if (!encoders.empty()) {
        auto comp = net.add_compound(node, "Voice Encoder Schemes");
        if (comp)
            for (const VoiceEncoder& e : encoders) {
                auto row = net.add_row(*comp);
                if (!row) break;
                set(net, *row, "Name", e.name);
                set(net, *row, "Codec Type", e.codec);
                set(net, *row, "Frame Size", e.frame_size);
                set(net, *row, "Lookahead Size", e.lookahead);
                set(net, *row, "DSP Processing Ratio", e.dsp_ratio);
                set(net, *row, "Coding Rate", e.coding_rate);
                set(net, *row, "Speech Activity Detection", e.silence_suppression ? 1 : 0);
                set(net, *row, "Equipment Impairment Factor (Ie)", e.ie);
                set(net, *row, "Packet Loss Robustness Factor (Bpl)", e.bpl);
            }
    }
    if (!environments.empty()) {
        auto comp = net.add_compound(node, "Voice Conversation Environments");
        if (comp)
            for (const MosEnvironment& e : environments) {
                auto row = net.add_row(*comp);
                if (!row) break;
                set(net, *row, "Name", e.name);
                set(net, *row, "Communication System", e.communication_system);
                set(net, *row, "R0", e.r0);
                set(net, *row, "Is", e.is);
                set(net, *row, "D1", e.d1);
                set(net, *row, "D2", e.d2);
                set(net, *row, "D3", e.d3);
                set(net, *row, "G711 G1", e.g711_g1);
                set(net, *row, "G711 G2", e.g711_g2);
                set(net, *row, "G711 G3", e.g711_g3);
                set(net, *row, "Other G1", e.other_g1);
                set(net, *row, "Other G2", e.other_g2);
                set(net, *row, "Other G3", e.other_g3);
                set(net, *row, "Playout Mode", e.playout.mode);
                set(net, *row, "Playout Nominal Value", e.playout.nominal);
                set(net, *row, "Playout Maximum Value", e.playout.maximum);
                set(net, *row, "Playout Minimum Value", e.playout.minimum);
                set(net, *row, "Sliding Mean Coefficient", e.playout.coefficient);
                set(net, *row, "Buffer Sizing Interval", e.playout.interval);
            }
    }
    if (!advantage.empty()) {
        auto comp = net.add_compound(node, "MOS Advantage Factors");
        if (comp)
            for (const auto& [name, value] : advantage) {
                auto row = net.add_row(*comp);
                if (!row) break;
                set(net, *row, "Communication System", name);
                set(net, *row, "Value", value);
            }
    }
}

void write_profiles(Network& net, ObjId node, const std::vector<ProfileDef>& profiles) {
    auto comp = net.add_compound(node, "Profile Configuration");
    if (!comp) return;
    for (const ProfileDef& p : profiles) {
        auto row = net.add_row(*comp);
        if (!row) return;
        const ObjId r = *row;
        set(net, r, "Profile Name", p.name);
        set(net, r, "Operation Mode",
            std::string(p.mode == OperationMode::SerialRandom ? "Serial (Random)"
                        : p.mode == OperationMode::Simultaneous ? "Simultaneous"
                                                                : "Serial (Ordered)"));
        set(net, r, "Start Time", p.start_time);
        set(net, r, "Duration", p.duration);
        set(net, r, "Inter-repetition Time", p.inter_repetition_time);
        set(net, r, "Number of Repetitions", p.repetitions);
        set(net, r, "Repetition Pattern",
            std::string(p.pattern == RepetitionPattern::Concurrent ? "Concurrent" : "Serial"));
        auto apps = net.add_compound(r, "Applications");
        if (!apps) return;
        for (const ProfileAppRow& a : p.apps) {
            auto ar = net.add_row(*apps);
            if (!ar) return;
            set(net, *ar, "Name", a.name);
            set(net, *ar, "Start Time Offset", a.start_offset);
            set(net, *ar, "Duration", a.duration);
            set(net, *ar, "Inter-repetition Time", a.inter_repetition_time);
            set(net, *ar, "Number of Repetitions", a.repetitions);
            set(net, *ar, "Repetition Pattern",
                std::string(a.pattern == RepetitionPattern::Concurrent ? "Concurrent" : "Serial"));
        }
    }
}

void write_tasks(Network& net, ObjId node, const std::vector<TaskDef>& tasks) {
    auto comp = net.add_compound(node, "Task Specification");
    if (!comp) return;
    for (const TaskDef& t : tasks) {
        auto row = net.add_row(*comp);
        if (!row) return;
        set(net, *row, "Task Name", t.name);
        auto phases = net.add_compound(*row, "Manual Configuration");
        if (!phases) return;
        for (const PhaseDef& p : t.phases) {
            auto pr = net.add_row(*phases);
            if (!pr) return;
            set(net, *pr, "Phase Name", p.name);
            set(net, *pr, "Start Phase After", p.start_after);
            set(net, *pr, "Source", p.source);
            set(net, *pr, "Destination", p.destination);
            write_traffic(net, *pr, "Source->Dest ", p.src_dest);
            write_traffic(net, *pr, "Dest->Source ", p.dest_src);
            set(net, *pr, "REQ/RESP Pattern",
                std::string(p.pattern == ReqRespPattern::Concurrent ? "REQ->REQ->....RESP->.... (Concurrent)"
                                                                    : "REQ->RESP->REQ->RESP.... (Serial)"));
            const char* end = "Final Response Arrives at Source";
            switch (p.end_when) {
                case PhaseEnd::FinalRequestLeavesSource: end = "Final Request Leaves Source"; break;
                case PhaseEnd::FinalRequestArrivesAtDestination: end = "Final Request Arrives at Destination"; break;
                case PhaseEnd::FinalResponseLeavesDestination: end = "Final Response Leaves Destination"; break;
                case PhaseEnd::FinalResponseArrivesAtSource: break;
            }
            set(net, *pr, "End Phase When", std::string(end));
            set(net, *pr, "Max Phase Duration", p.max_duration);
            set(net, *pr, "Timeout Action", std::string(p.timeout_action == 1 ? "Skip To Next Task" : "Skip To Next Phase"));
        }
    }
}

void write_supported_profiles(Network& net, ObjId app, const std::vector<std::string>& profiles) {
    auto comp = net.add_compound(app, "Supported Profiles");
    if (!comp) return;
    for (const std::string& p : profiles) {
        auto row = net.add_row(*comp);
        if (!row) return;
        set(net, *row, "Profile Name", p);
        set(net, *row, "Traffic Type", 100.0);
    }
}

void write_supported_services(Network& net, ObjId app, const std::vector<ServiceRow>& services) {
    auto comp = net.add_compound(app, "Services");
    if (!comp) return;
    for (const ServiceRow& s : services) {
        auto row = net.add_row(*comp);
        if (!row) return;
        set(net, *row, "Name", s.name);
        set(net, *row, "Service Status", std::string(s.enabled ? "Enabled" : "Disabled"));
        set(net, *row, "Processing Speed", s.processing_speed);
        set(net, *row, "Overhead", s.overhead);
        set(net, *row, "Selection Weight", s.selection_weight);
        if (s.tos < 0)
            set(net, *row, "Type of Service", std::string("As Requested by Client"));
        else
            set(net, *row, "Type of Service", static_cast<int>(s.tos));
    }
}

void write_destination_preference(Network& net, ObjId app, std::string symbolic_name, std::string application,
                                  const std::vector<std::pair<std::string, double>>& actual_servers) {
    auto comp = net.attr_exists(app, "Destination Preferences")
                    ? net.attr(app, "Destination Preferences").and_then([](const AttrValue& v) {
                          return std::holds_alternative<ObjId>(v) ? std::optional<ObjId>{std::get<ObjId>(v)}
                                                                  : std::optional<ObjId>{};
                      })
                    : std::optional<ObjId>{};
    if (!comp) {
        auto made = net.add_compound(app, "Destination Preferences");
        if (!made) return;
        comp = *made;
    }
    auto row = net.add_row(*comp);
    if (!row) return;
    set(net, *row, "Symbolic Name", std::move(symbolic_name));
    set(net, *row, "Application", std::move(application));
    auto actual = net.add_compound(*row, "Actual Name");
    if (!actual) return;
    for (const auto& [name, weight] : actual_servers) {
        auto ar = net.add_row(*actual);
        if (!ar) return;
        set(net, *ar, "Name", name);
        set(net, *ar, "Selection Weight", weight);
    }
}

void write_transport_protocol(Network& net, ObjId app, std::optional<AppKind> kind, std::string protocol) {
    if (!kind) {
        set(net, app, "Transport Protocol", std::move(protocol));
        return;
    }
    const char* attr = "Custom Application Transport";
    switch (*kind) {
        case AppKind::Custom: attr = "Custom Application Transport"; break;
        case AppKind::Database: attr = "Database Transport"; break;
        case AppKind::Email: attr = "Email Transport"; break;
        case AppKind::Ftp: attr = "Ftp Transport"; break;
        case AppKind::Http: attr = "Http Transport"; break;
        case AppKind::Print: attr = "Print Transport"; break;
        case AppKind::RemoteLogin: attr = "Remote Login Transport"; break;
        case AppKind::Video: attr = "Video Conferencing Transport"; break;
        case AppKind::Voice: attr = "Voice Transport"; break;
    }
    set(net, app, attr, std::move(protocol));
}

// Factories (used by register.cpp).
std::unique_ptr<process::Process> make_application_config(EnvPtr env) {
    return std::make_unique<ApplicationConfig>(std::move(env));
}
std::unique_ptr<process::Process> make_profile_config(EnvPtr env) {
    return std::make_unique<ProfileConfig>(std::move(env));
}
std::unique_ptr<process::Process> make_task_config(EnvPtr env) { return std::make_unique<TaskConfig>(std::move(env)); }

}  // namespace netlab::apps
