#include <algorithm>
#include <limits>
#include <set>
#include <utility>

#include "envelope.hpp"
#include "netlab/process/json.hpp"
#include "netlab/process/module.hpp"

namespace netlab::process {

Network::Network(NetworkConfig cfg) : cfg_(cfg) {
    if (cfg_.partitions == 0) cfg_.partitions = 1;
    if (cfg_.threads == 0) cfg_.threads = 1;
    if (cfg_.end_lookahead < SimTime{}) cfg_.end_lookahead = SimTime{};
    // The kernel's run-ahead cap is what makes `op_sim_end` a simulation-time fact rather than a
    // race: with it, no partition can have executed an event later than end_cutoff() when the end
    // time becomes known, so the delivered set is the same for every partition count. A model that
    // lets `op_sim_end` drop nothing (end_lookahead == max) needs no cap.
    kernel::Config kc;
    kc.partitions = cfg_.partitions;
    kc.threads = cfg_.threads;
    kc.max_run_ahead = cfg_.end_lookahead;
    sim_ = std::make_unique<kernel::Simulation>(kc);
    attrs_ = std::make_shared<MapAttrStore>();
    objects_.push_back(Object{ObjType::Network, "top", kInvalidObjId, {}});
    for (std::uint32_t p = 0; p < cfg_.partitions; ++p) pk_ids_.emplace_back(static_cast<std::uint16_t>(p + 1));
}

Network::~Network() = default;

ObjId Network::new_object(ObjType t, std::string name, ObjId parent) {
    const auto id = static_cast<ObjId>(objects_.size());
    objects_.push_back(Object{t, std::move(name), parent, {}});
    if (parent != kInvalidObjId && parent < id) objects_[parent].children.push_back(id);
    return id;
}

// ---- topology ---------------------------------------------------------------------------------

KpResult<ObjId> Network::add_node(std::string name, kernel::PartitionId partition) {
    if (started_) return kp_fail(KpError::Running);
    if (partition >= cfg_.partitions) return kp_fail(KpError::InvalidArgument);
    if (name.empty() || find_child(0, ObjType::Node, name)) return kp_fail(KpError::Duplicate);
    const ObjId id = new_object(ObjType::Node, std::move(name), 0);
    node_part_[id] = partition;
    return id;
}

KpResult<ObjId> Network::add_module(ObjId node, std::string name, ModuleKind kind, ModuleAttrs attrs) {
    if (started_) return kp_fail(KpError::Running);
    if (!valid(node) || objects_[node].type != ObjType::Node) return kp_fail(KpError::InvalidObject);
    if (name.empty()) return kp_fail(KpError::InvalidArgument);
    if (find_child(node, ObjType::Processor, name) || find_child(node, ObjType::Queue, name))
        return kp_fail(KpError::Duplicate);
    const ProcessFactory* f = models_.find(attrs.process_model);
    if (!f) return kp_fail(KpError::NotFound);
    InterruptSettings intr;
    if (attrs.intrpts) {
        intr = *attrs.intrpts;
    } else {
        std::unique_ptr<Process> probe = (*f)();
        if (!probe) return kp_fail(KpError::InvalidArgument);
        intr = probe->fsm().intrpts;
    }
    const kernel::PartitionId part = partition_of_node(node);
    const ObjId id = new_object(kind == ModuleKind::Queue ? ObjType::Queue : ObjType::Processor, std::move(name), node);
    auto mod = std::make_unique<ProcessorModule>(*this, id, node, kind, attrs, intr);
    ProcessorModule* raw = mod.get();
    auto kid = sim_->add_module(part, [raw](kernel::Context& c, const kernel::Message& m) { raw->handle(c, m); });
    if (!kid) return kp_fail(KpError::Kernel);
    mod->kid_ = *kid;
    mod->part_ = part;
    mod->hname_ = hname(id);
    if (kind == ModuleKind::Queue) {
        for (std::uint32_t i = 0; i < attrs.subqueues; ++i) {
            new_object(ObjType::Subqueue, "subq_" + std::to_string(i), id);
            mod->subq_.emplace_back(attrs.pk_capacity, attrs.bit_capacity, SimTime{});
        }
    }
    attrs_->set(id, "process model", AttrValue{attrs.process_model});
    {  // the model's attribute defaults, unless the caller set them already
        std::unique_ptr<Process> probe = (*f)();
        if (probe)
            for (const AttrDef& a : probe->fsm().attributes)
                if (!attrs_->exists(id, a.name)) attrs_->set(id, a.name, a.default_value);
    }
    attrs_->set(id, "begsim intrpt", AttrValue{static_cast<std::int64_t>(intr.begsim ? 1 : 0)});
    attrs_->set(id, "endsim intrpt", AttrValue{static_cast<std::int64_t>(intr.endsim ? 1 : 0)});
    attrs_->set(id, "failure intrpts", AttrValue{std::string(to_string(intr.failure))});
    attrs_->set(id, "recovery intrpts", AttrValue{std::string(to_string(intr.recovery))});
    attrs_->set(id, "intrpt interval",
                AttrValue{intr.interval > SimTime{} ? intr.interval.seconds() : kDisabledDouble});
    attrs_->set(id, "priority", AttrValue{static_cast<std::int64_t>(intr.priority)});
    attrs_->set(id, "super priority", AttrValue{static_cast<std::int64_t>(intr.super_priority ? 1 : 0)});
    mod_index_[id] = mods_.size();
    mods_.push_back(std::move(mod));
    if (auto r = raw->init_root(); !r) return kp_fail(r.error());
    return id;
}

KpStatus Network::connect_kernel(ProcessorModule& a, ProcessorModule& b, SimTime delay) {
    const auto key = std::pair<kernel::ModuleId, kernel::ModuleId>{a.kid_, b.kid_};
    SimTime la = delay;
    if (auto it = lookahead_.find(key); it != lookahead_.end()) la = std::min(it->second, delay);
    if (a.part_ != b.part_ && la <= SimTime{}) return kp_fail(KpError::CrossPartition);
    auto r = sim_->connect(a.kid_, b.kid_, la);
    if (!r) return kp_fail(KpError::Kernel);
    lookahead_[key] = la;
    return {};
}

KpResult<ObjId> Network::add_stream(ObjId from, ObjId to, StreamAttrs attrs) {
    if (started_) return kp_fail(KpError::Running);
    ProcessorModule* a = module(from);
    ProcessorModule* b = module(to);
    if (!a || !b) return kp_fail(KpError::InvalidObject);
    if (attrs.delay < SimTime{} || attrs.src_index < 0 || attrs.dest_index < 0) return kp_fail(KpError::InvalidArgument);
    const bool cross = a->part_ != b->part_;
    if (cross && (attrs.delay <= SimTime{} || attrs.method == IntrptMethod::Forced)) return kp_fail(KpError::CrossPartition);
    if (static_cast<std::size_t>(attrs.src_index) < a->out_.size() &&
        a->out_[static_cast<std::size_t>(attrs.src_index)].stream != kInvalidObjId)
        return kp_fail(KpError::Duplicate);
    if (static_cast<std::size_t>(attrs.dest_index) < b->in_.size() &&
        b->in_[static_cast<std::size_t>(attrs.dest_index)].stream != kInvalidObjId)
        return kp_fail(KpError::Duplicate);
    const ObjId parent = a->node_ == b->node_ ? a->node_ : ObjId{0};
    const ObjId id = new_object(ObjType::Stream, "strm_" + std::to_string(objects_.size()), parent);
    if (auto r = a->add_out_stream(attrs.src_index, id, to, attrs.dest_index, attrs.delay, attrs.method); !r)
        return kp_fail(r.error());
    if (auto r = b->add_in_stream(attrs.dest_index, id, from, attrs.src_index); !r) return kp_fail(r.error());
    streams_[id] = StreamRec{from, to, attrs};
    attrs_->set(id, "src stream", AttrValue{static_cast<std::int64_t>(attrs.src_index)});
    attrs_->set(id, "dest stream", AttrValue{static_cast<std::int64_t>(attrs.dest_index)});
    attrs_->set(id, "delay", AttrValue{attrs.delay.seconds()});
    attrs_->set(id, "interrupt method",
                AttrValue{std::string(attrs.method == IntrptMethod::Forced ? "forced" : "scheduled")});
    if (auto r = connect_kernel(*a, *b, attrs.delay); !r) return kp_fail(r.error());
    return id;
}

KpResult<ObjId> Network::add_statwire(ObjId from, ObjId to, StatwireAttrs attrs) {
    if (started_) return kp_fail(KpError::Running);
    ProcessorModule* a = module(from);
    ProcessorModule* b = module(to);
    if (!a || !b) return kp_fail(KpError::InvalidObject);
    if (attrs.delay < SimTime{} || attrs.dest_index < 0 || attrs.src_stat.empty()) return kp_fail(KpError::InvalidArgument);
    const bool cross = a->part_ != b->part_;
    if (cross && (attrs.delay <= SimTime{} || attrs.method == IntrptMethod::Forced)) return kp_fail(KpError::CrossPartition);
    if (static_cast<std::size_t>(attrs.dest_index) < b->instat_.size() &&
        b->instat_[static_cast<std::size_t>(attrs.dest_index)].wire != kInvalidObjId)
        return kp_fail(KpError::Duplicate);
    const ObjId parent = a->node_ == b->node_ ? a->node_ : ObjId{0};
    const ObjId id = new_object(ObjType::Statwire, "stat_" + std::to_string(objects_.size()), parent);
    if (auto r = a->add_out_statwire(id, attrs.src_stat, to, attrs.dest_index, attrs.delay, attrs.method, attrs.triggers); !r)
        return kp_fail(r.error());
    if (auto r = b->add_in_statwire(attrs.dest_index, id, from); !r) return kp_fail(r.error());
    wires_[id] = WireRec{from, to, attrs};
    const auto toggle = [](bool on) { return AttrValue{std::string(on ? "enabled" : "disabled")}; };
    attrs_->set(id, "src stat", AttrValue{attrs.src_stat});
    attrs_->set(id, "dest stat", AttrValue{"instat [" + std::to_string(attrs.dest_index) + "]"});
    attrs_->set(id, "delay", AttrValue{attrs.delay.seconds()});
    attrs_->set(id, "interrupt method",
                AttrValue{std::string(attrs.method == IntrptMethod::Forced ? "forced" : "scheduled")});
    attrs_->set(id, "rising edge trigger", toggle(attrs.triggers.rising));
    attrs_->set(id, "falling edge trigger", toggle(attrs.triggers.falling));
    attrs_->set(id, "repeated value trigger", toggle(attrs.triggers.repeated));
    attrs_->set(id, "zero crossing trigger", toggle(attrs.triggers.zero_crossing));
    attrs_->set(id, "low threshold trigger", AttrValue{attrs.triggers.low});
    attrs_->set(id, "high threshold trigger", AttrValue{attrs.triggers.high});
    if (auto r = connect_kernel(*a, *b, attrs.delay); !r) return kp_fail(r.error());
    return id;
}

KpResult<ObjId> Network::add_compound(ObjId owner, std::string name) {
    if (started_) return kp_fail(KpError::Running);
    if (!valid(owner) || name.empty()) return kp_fail(KpError::InvalidObject);
    const ObjId id = new_object(ObjType::Generic, name, owner);
    attrs_->set(owner, name, AttrValue{id});
    return id;
}

KpResult<ObjId> Network::add_row(ObjId compound) {
    if (started_) return kp_fail(KpError::Running);
    if (!valid(compound) || objects_[compound].type != ObjType::Generic) return kp_fail(KpError::InvalidObject);
    const auto n = objects_[compound].children.size();
    return new_object(ObjType::Generic, "row_" + std::to_string(n), compound);
}

// ---- attributes ------------------------------------------------------------------------------

void Network::set_attr(ObjId obj, std::string_view name, AttrValue v) {
    attrs_->set(obj, name, v);
    if (!valid(obj)) return;
    if (objects_[obj].type == ObjType::Statwire) apply_statwire_attr(obj, name, v);
    if (objects_[obj].type == ObjType::Stream) apply_stream_attr(obj, name, v);
}

// Statistic-wire attributes a model may read or rewrite at run time (the WLAN and Ethernet MAC
// models do both). The wire object holds them; this keeps the owning module's copy in step.
void Network::apply_statwire_attr(ObjId wire, std::string_view name, const AttrValue& v) {
    auto it = wires_.find(wire);
    if (it == wires_.end()) return;
    ProcessorModule* src = module(it->second.from);
    if (!src) return;
    for (auto& w : src->wires_out_) {
        if (w.wire != wire) continue;
        StatwireTriggers& t = w.trig;
        if (name == "rising edge trigger") {
            if (auto b = attr_as_toggle(v)) t.rising = *b;
        } else if (name == "falling edge trigger") {
            if (auto b = attr_as_toggle(v)) t.falling = *b;
        } else if (name == "repeated value trigger") {
            if (auto b = attr_as_toggle(v)) t.repeated = *b;
        } else if (name == "zero crossing trigger") {
            if (auto b = attr_as_toggle(v)) t.zero_crossing = *b;
        } else if (name == "low threshold trigger") {
            if (auto d = attr_as_double(v)) t.low = *d;
        } else if (name == "high threshold trigger") {
            if (auto d = attr_as_double(v)) t.high = *d;
        } else if (name == "delay") {
            if (auto d = attr_as_double(v); d && *d >= 0) w.delay = SimTime::from_seconds(*d);
        } else if (name == "interrupt method") {
            if (auto str = attr_as_string(v))
                w.method = *str == "forced" ? IntrptMethod::Forced : IntrptMethod::Scheduled;
        }
        it->second.attrs.triggers = w.trig;
        it->second.attrs.delay = w.delay;
        it->second.attrs.method = w.method;
    }
}

void Network::apply_stream_attr(ObjId stream_id, std::string_view name, const AttrValue& v) {
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) return;
    ProcessorModule* src = module(it->second.from);
    if (!src) return;
    for (auto& o : src->out_) {
        if (o.stream != stream_id) continue;
        if (name == "delay") {
            if (auto d = attr_as_double(v); d && *d >= 0) o.delay = SimTime::from_seconds(*d);
        } else if (name == "interrupt method") {
            if (auto str = attr_as_string(v))
                o.method = *str == "forced" ? IntrptMethod::Forced : IntrptMethod::Scheduled;
        }
        it->second.attrs.delay = o.delay;
        it->second.attrs.method = o.method;
    }
}
std::optional<AttrValue> Network::attr(ObjId obj, std::string_view name) const { return attrs_->get(obj, name); }
bool Network::attr_exists(ObjId obj, std::string_view name) const { return attrs_->exists(obj, name); }
std::optional<double> Network::attr_symbol(ObjId obj, std::string_view name, std::string_view text) const {
    const ProcessorModule* m = module(obj);
    if (!m) return std::nullopt;
    const Process* p = m->process(m->root());
    if (!p) return std::nullopt;
    for (const AttrDef& a : p->fsm().attributes) {
        if (a.name != name) continue;
        for (const auto& [sym, value] : a.symbols)
            if (sym == text) return value;
        return std::nullopt;
    }
    return std::nullopt;
}

void Network::set_sim_attr(std::string_view name, AttrValue v) { sim_attrs_[std::string(name)] = std::move(v); }
std::optional<AttrValue> Network::sim_attr(std::string_view name) const {
    auto it = sim_attrs_.find(name);
    if (it == sim_attrs_.end()) return std::nullopt;
    return it->second;
}

// ---- external posts ---------------------------------------------------------------------------

KpStatus Network::post_type(ProcessorModule& m, SimTime at, IntrptType t, int code, ObjId source, kernel::Priority prio) {
    auto env = std::make_shared<ProcessorModule::Envelope>();
    env->type = t;
    env->code = code;
    env->source = source;
    kernel::Message msg;
    msg.kind = static_cast<std::uint32_t>(t);
    msg.a = static_cast<std::uint64_t>(static_cast<std::uint32_t>(code));
    msg.payload = std::move(env);
    auto r = sim_->post(m.kid_, at, std::move(msg), prio);
    if (!r) return kp_fail(KpError::Kernel);
    return {};
}

// `local only` modules hear about their own node/module, `network wide` modules about every
// failing object; op_intrpt_source() is the node of the failing object.
KpStatus Network::post_failure(ObjId obj, SimTime at, bool recover) {
    if (!valid(obj)) return kp_fail(KpError::InvalidObject);
    const Object& o = objects_[obj];
    if (o.type != ObjType::Node && o.type != ObjType::Processor && o.type != ObjType::Queue)
        return kp_fail(KpError::InvalidObject);
    const ObjId src_node = o.type == ObjType::Node ? obj : o.parent;
    for (auto& m : mods_) {
        const FailMode mode = recover ? m->intrpts_.recovery : m->intrpts_.failure;
        if (mode == FailMode::Disabled) continue;
        const bool local = (o.type == ObjType::Node && m->node_ == obj) || m->self_ == obj;
        if (mode == FailMode::LocalOnly && !local) continue;
        const IntrptType t = recover ? IntrptType::Recover : IntrptType::Fail;
        if (auto r = post_type(*m, at, t, 0, src_node, 0); !r) return r;
    }
    return {};
}

KpStatus Network::fail(ObjId obj, SimTime at) { return post_failure(obj, at, false); }
KpStatus Network::recover(ObjId obj, SimTime at) { return post_failure(obj, at, true); }

KpStatus Network::post_remote(ObjId module_id, SimTime at, int code) {
    ProcessorModule* m = module(module_id);
    if (!m) return kp_fail(KpError::InvalidObject);
    return post_type(*m, at, IntrptType::Remote, code, kInvalidObjId, 0);
}

// ---- run -------------------------------------------------------------------------------------

KpStatus Network::run_until(SimTime end, bool final) {
    if (finished_) return kp_fail(KpError::SimEnded);
    if (end < sim_->now()) return kp_fail(KpError::InvalidArgument);
    if (!started_) {
        started_ = true;
        const SimTime t0 = sim_->now();
        run_start_ = t0;
        for (auto& m : mods_) {
            if (m->disabled_) continue;
            if (m->intrpts_.begsim) {
                if (auto r = post_type(*m, t0, IntrptType::BeginSim, 0, kInvalidObjId, std::numeric_limits<kernel::Priority>::min()); !r)
                    return r;
            } else if (m->intrpts_.interval > SimTime{}) {
                if (auto r = post_type(*m, t0 + m->intrpts_.interval, IntrptType::Regular, 0, kInvalidObjId, 0); !r) return r;
            }
        }
    }
    auto r = sim_->run_until(end);
    if (!r) {
        report(RunError{RunError::Kind::Kernel, kInvalidObjId, std::string("kernel: ") + std::string(kernel::to_string(r.error()))});
        return kp_fail(KpError::Kernel);
    }
    if (final || sim_ended()) {
        const SimTime t = sim_->now();
        for (auto& m : mods_) {
            if (m->disabled_ || !m->intrpts_.endsim) continue;
            if (auto p = post_type(*m, t, IntrptType::EndSim, 0, kInvalidObjId, std::numeric_limits<kernel::Priority>::max()); !p)
                return p;
        }
        auto r2 = sim_->run_until(t);
        finished_ = true;
        // The termination blocks, after the last endsim interrupt and before anything reads the
        // results: a model's end-of-run obligation is the last thing the run does. The order is
        // module creation order and then slot order, which is a property of the topology and not
        // of the partitioning, so it is the same for every thread count. They run even when the
        // kernel ended badly - a counter that has to be flushed still has to be flushed.
        for (auto& m : mods_) m->run_terminations();
        if (!r2) return kp_fail(KpError::Kernel);
    }
    return {};
}

KpStatus Network::diagnose(ObjId module_id) {
    ProcessorModule* m = module(module_id);
    if (!m) return kp_fail(KpError::InvalidObject);
    return m->diagnose();
}

void Network::diagnose_all() {
    for (auto& m : mods_) (void)m->diagnose();
}

// ---- errors / messages ------------------------------------------------------------------------

std::vector<RunError> Network::errors() const {
    std::lock_guard lk(mu_);
    std::vector<RunError> out = errors_;
    std::stable_sort(out.begin(), out.end(), [](const RunError& a, const RunError& b) {
        if (a.time != b.time) return a.time < b.time;
        return a.module < b.module;
    });
    return out;
}
// The cutoff is a model constant: the end time plus NetworkConfig::end_lookahead, the same for one
// partition and for many (the kernel's run-ahead cap makes that enforceable - see the ctor).
SimTime Network::end_cutoff() const {
    const SimTime e = end_time();
    if (e == SimTime::max() || cfg_.end_lookahead.ps() > SimTime::max().ps() - e.ps()) return SimTime::max();
    return e + cfg_.end_lookahead;
}
ObjId Network::end_module() const {
    std::lock_guard lk(mu_);
    return end_module_;
}
std::string Network::end_message() const {
    std::lock_guard lk(mu_);
    return end_message_;
}
// The earliest call wins (ties by module objid), so the end time does not depend on which
// partition's thread got there first.
void Network::end_simulation(ObjId module_id, std::string message, SimTime at) {
    std::lock_guard lk(mu_);
    const SimTime cur = end_time();
    const bool first = cur == SimTime::max();
    if (first || at < cur || (at == cur && module_id < end_module_)) {
        end_message_ = std::move(message);
        end_module_ = module_id;
        end_ps_.store(at.ps(), std::memory_order_relaxed);
    }
    log_.push_back(LogEntry{at, module_id, log_seq_++,
                            (module_id != kInvalidObjId ? hname(module_id) : std::string("(external)")) +
                                ": simulation ended: " + end_message_});
}
void Network::report(RunError e) {
    std::lock_guard lk(mu_);
    errors_.push_back(std::move(e));
}
void Network::log_at(const ProcessorModule& m, std::string line) { log(std::move(line), m.objid(), m.now()); }
void Network::log(std::string line, ObjId module_id, SimTime at) {
    std::lock_guard lk(mu_);
    log_.push_back(LogEntry{at, module_id, log_seq_++, std::move(line)});
}
std::vector<std::string> Network::logs() const {
    std::lock_guard lk(mu_);
    std::vector<const LogEntry*> rows;
    rows.reserve(log_.size());
    for (const LogEntry& e : log_) rows.push_back(&e);
    std::sort(rows.begin(), rows.end(), [](const LogEntry* a, const LogEntry* b) {
        if (a->time != b->time) return a->time < b->time;
        if (a->module != b->module) return a->module < b->module;
        return a->seq < b->seq;
    });
    std::vector<std::string> out;
    out.reserve(rows.size());
    for (const LogEntry* e : rows) out.push_back(e->text);
    return out;
}

// ---- objects ---------------------------------------------------------------------------------

std::string Network::hname(ObjId id) const {
    if (!valid(id)) return {};
    std::vector<std::string_view> parts;
    for (ObjId cur = id; cur != kInvalidObjId && cur != 0 && valid(cur); cur = objects_[cur].parent)
        parts.push_back(objects_[cur].name);
    std::string out;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (!out.empty()) out.push_back('.');
        out += *it;
    }
    return out;
}

std::optional<ObjId> Network::find_child(ObjId parent, ObjType type, std::string_view name) const {
    if (!valid(parent)) return std::nullopt;
    for (ObjId c : objects_[parent].children)
        if (objects_[c].type == type && objects_[c].name == name) return c;
    return std::nullopt;
}

std::vector<ObjId> Network::objects_of(ObjType type) const {
    std::vector<ObjId> out;
    for (ObjId i = 0; i < objects_.size(); ++i)
        if (objects_[i].type == type) out.push_back(i);
    return out;
}

ProcessorModule* Network::module(ObjId id) {
    auto it = mod_index_.find(id);
    return it == mod_index_.end() ? nullptr : mods_[it->second].get();
}
const ProcessorModule* Network::module(ObjId id) const {
    auto it = mod_index_.find(id);
    return it == mod_index_.end() ? nullptr : mods_[it->second].get();
}

kernel::PartitionId Network::partition_of_node(ObjId node) const {
    auto it = node_part_.find(node);
    return it == node_part_.end() ? 0 : it->second;
}

const Network::StreamRec* Network::stream(ObjId id) const {
    auto it = streams_.find(id);
    return it == streams_.end() ? nullptr : &it->second;
}
const Network::WireRec* Network::statwire(ObjId id) const {
    auto it = wires_.find(id);
    return it == wires_.end() ? nullptr : &it->second;
}

std::vector<ObjId> Network::associations(ObjId module_id, TopoAssoc assoc, ObjType type) const {
    std::vector<ObjId> out;
    const bool want_in = assoc == TopoAssoc::In || assoc == TopoAssoc::Through;
    const bool want_out = assoc == TopoAssoc::Out || assoc == TopoAssoc::Through;
    if (type == ObjType::Stream) {
        for (const auto& [id, rec] : streams_)
            if ((want_in && rec.to == module_id) || (want_out && rec.from == module_id)) out.push_back(id);
    } else if (type == ObjType::Statwire) {
        for (const auto& [id, rec] : wires_)
            if ((want_in && rec.to == module_id) || (want_out && rec.from == module_id)) out.push_back(id);
    }
    return out;  // map order == objid order
}

// ---- statistics -------------------------------------------------------------------------------

const std::vector<Sample>* Network::local_stat(ObjId module_id, std::string_view name, int index) const {
    const ProcessorModule* m = module(module_id);
    if (!m) return nullptr;
    const auto* rec = m->find_stat(name, index, StatScope::Local);
    return rec ? &rec->samples : nullptr;
}

const std::vector<Sample>* Network::object_stat(ObjId module_id, ObjId object, std::string_view name,
                                                int index) const {
    const ProcessorModule* m = module(module_id);
    if (!m) return nullptr;
    const auto* rec = m->find_obj_stat(object, name, index, StatScope::Local);
    return rec ? &rec->samples : nullptr;
}

// A global statistic is network-wide: every module that registers the name contributes to one
// series, which is measured -- a global statistic's hierarchical name is a bare
// `<group>.<statistic>` with no node path (sim/docs/validation.md, section on name composition).
// What was missing is the other half of its identity. The reference registers a global with a
// dimension index exactly as it registers a local one:
//
//     *stathandle_ptr = op_stat_reg (stat_name_str, dim_stat_desc_handle_ptr->next_dim_index,
//                                    (SimT_Stat_Scope) stat_type);
//
// -- oms_dim_stat_support.ex.c:366, the `else` arm of a branch whose `if` is the LOCAL case and
// calls `op_stat_obj_reg` with the same `next_dim_index`. We stored `dim_index` on every
// `StatRec` and then ignored it here, so a model registering one name across several indices got
// one interleaved mixture back and no way to ask for a single index. OSPF registers four names
// across `kMaxAreaStat` = 16 areas (ospf/src/stats.cpp:87-93), so sixty-four series were being
// written, kept, and left unreachable. Finding U4.
//
// `kAnyStatIndex` is deliberately NOT `kStatIndexNone`: `kStatIndexNone` (-1) is a real index,
// the one an undimensioned statistic carries, so it cannot also mean "every index". A bare
// `global_stat(name)` keeps its old meaning -- every index merged -- so no existing caller and no
// determinism digest moves.
std::vector<Sample> Network::global_stat(std::string_view name, int index) const {
    struct Row {
        SimTime t;
        ObjId module;
        std::size_t seq;
        double v;
    };
    std::vector<Row> rows;
    for (const auto& m : mods_)
        for (const auto& rec : m->stats_) {
            if (rec.scope != StatScope::Global || rec.name != name) continue;
            if (index != kAnyStatIndex && rec.dim_index != index) continue;
            for (std::size_t i = 0; i < rec.samples.size(); ++i)
                rows.push_back(Row{rec.samples[i].time, m->self_, i, rec.samples[i].value});
        }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.t != b.t) return a.t < b.t;
        if (a.module != b.module) return a.module < b.module;
        return a.seq < b.seq;
    });
    std::vector<Sample> out;
    out.reserve(rows.size());
    for (const auto& r : rows) out.push_back(Sample{r.t, r.v});
    return out;
}

std::vector<std::string> Network::global_stat_names() const {
    std::set<std::string> names;
    for (const auto& m : mods_)
        for (const auto& rec : m->stats_)
            if (rec.scope == StatScope::Global) names.insert(rec.name);
    return {names.begin(), names.end()};
}

// The names above with their dimension indices, which is what a harness needs to walk every global
// series rather than every global name. Sorted by name then index, and deduplicated across
// modules, because a network-wide global that three modules write is still one series per index.
//
// NOT measured, and so NOT asserted anywhere: whether the reference's own `-record_gstats TRUE`
// capture emits one row per (name, index) or one row per name for a dimensioned global. Answering
// that needs an OSPF scenario on the reference install, which this change did not run. Until it is
// answered, `global_stat_names()` keeps its name-only meaning and nothing is re-keyed on the
// strength of a guess.
std::vector<std::pair<std::string, int>> Network::global_stat_keys() const {
    std::set<std::pair<std::string, int>> keys;
    for (const auto& m : mods_)
        for (const auto& rec : m->stats_)
            if (rec.scope == StatScope::Global) keys.emplace(rec.name, rec.dim_index);
    return {keys.begin(), keys.end()};
}

std::vector<ScalarRecord> Network::scalars() const {
    std::vector<ScalarRecord> out;
    for (const auto& m : mods_) out.insert(out.end(), m->scalars_.begin(), m->scalars_.end());
    return out;
}

results::Result<void> Network::write_results(results::RunWriter& w) const {
    const SimTime t_end = sim_ ? sim_->now() : run_start_;
    // Two modules CAN land on one vector: an object statistic (op_stat_obj_reg) is owned by the
    // topology object, so two modules registering the same name against the same object share the
    // series. The opening row belongs to the series, not to a registrant, so it is written once -
    // and this set is also what keeps a never-written second registration from adding a second one.
    std::set<std::pair<std::string, std::string>> opened;
    for (const auto& m : mods_) {
        for (const auto& rec : m->stats_) {
            if (rec.scope != StatScope::Local) continue;
            // A statistic the model never wrote is still a SERIES: the opening row is written
            // whether or not the writer ever writes again, so it comes out as exactly that one
            // row. Measured on three reference vectors (a counter, a rate and a filtered-frame
            // count) that no model in their scenario ever wrote.
            if (!rec.written && !rec.bounds.writes_anything()) continue;
            std::string name = rec.name;
            if (rec.dim_index != kStatIndexNone) name += " [" + std::to_string(rec.dim_index) + "]";
            // An object statistic belongs to the object it was registered against, not to the
            // module that registered it.
            const std::string owner = rec.owner == kInvalidObjId ? m->hname_ : hname(rec.owner);
            auto v = w.open_vector(owner, name);
            if (!v) return std::unexpected(v.error());
            results::SeriesBounds b = rec.bounds;
            if (!opened.insert({owner, name}).second) b.opening = false;
            results::write_series(**v, b, run_start_, t_end,
                                  [&] { for (const auto& s : rec.samples) (*v)->record(s.time, s.value); });
        }
    }
    // No opening row here, and that is the measured half of the rule rather than an omission: the
    // same statistic collected locally and globally in ONE run of the reference - same model, same
    // module, same conversion - gave 10002 elements opening `0 Undefined` against 10001 opening
    // with the first real sample. A global statistic is attached to no object, so there is no
    // object whose value at the run's start the row could carry.
    // One vector per (name, dimension index), with the same `" [i]"` suffix the LOCAL loop above
    // puts on a dimensioned local statistic -- that convention is already ours and already
    // measured, so the globals now follow it rather than inventing a second one. Walking
    // `global_stat_names()` here wrote one vector per NAME, so OSPF's four per-area statistics
    // came out as four vectors holding sixteen areas' samples interleaved by time and any
    // per-area reduction was unrecoverable from the output. Finding U4.
    //
    // OSPF is the only producer of indexed globals in the tree -- machine-checked across every
    // `op_stat_reg` call site: every other indexed registration is LOCAL, and BGP's four indexed
    // traffic statistics in particular are all `StatScope::Local` with its globals undimensioned.
    // No validation case reads an OSPF per-area global vector, so this renames nothing that is
    // compared today.
    for (const auto& [name, index] : global_stat_keys()) {
        std::string vname = name;
        if (index != kStatIndexNone) vname += " [" + std::to_string(index) + "]";
        auto v = w.open_vector(std::string(kGlobalOwner), vname);
        if (!v) return std::unexpected(v.error());
        for (const auto& s : global_stat(name, index)) (*v)->record(s.time, s.value);
    }
    for (const auto& s : scalars())
        if (auto r = w.write_scalar(s.owner, s.name, s.value); !r) return r;
    return w.flush();
}

KpResult<std::string> Network::model_json(std::string_view model) const {
    const ProcessFactory* f = models_.find(model);
    if (!f) return kp_fail(KpError::NotFound);
    std::unique_ptr<Process> p = (*f)();
    if (!p) return kp_fail(KpError::InvalidArgument);
    return fsm_to_json(p->fsm());
}

}  // namespace netlab::process
