// Validating loader: identifier/version check, FlatBuffers verification, bounded conversion,
// semantic validation. Hostile input must only ever produce an Error.
#include <cstring>
#include <fstream>
#include <new>
#include <utility>

#include "netlab/model/io.hpp"
#include "nlm_generated.h"

namespace netlab::model {
namespace {

namespace fb = netlab::model::fb;

struct Fail {
    Error e;
};

struct Ctx {
    std::vector<std::pair<const char*, long>> path;  // (field, index or -1)
    std::int64_t budget = 0;                          // remaining string-byte budget

    std::string render() const {
        std::string s;
        for (const auto& [n, i] : path) {
            if (!s.empty()) s += '.';
            s += n;
            if (i >= 0) s += "[" + std::to_string(i) + "]";
        }
        return s;
    }
    [[noreturn]] void fail(ErrorCode c, std::string msg) const { throw Fail{Error{c, render(), std::move(msg)}}; }
};

struct P {
    Ctx& c;
    P(Ctx& ctx, const char* name, long idx = -1) : c(ctx) { c.path.emplace_back(name, idx); }
    ~P() { c.path.pop_back(); }
    P(const P&) = delete;
    P& operator=(const P&) = delete;
};

std::string cvt_str(Ctx& c, const flatbuffers::String* s) {
    if (!s) return {};
    c.budget -= static_cast<std::int64_t>(s->size());
    if (c.budget < 0) c.fail(ErrorCode::LimitExceeded, "string data exceeds the amplification budget (shared strings?)");
    return std::string(s->c_str(), s->size());
}

template <class E>
E cvt_enum(Ctx& c, const char* field, E raw, std::uint8_t max_value) {
    if (static_cast<std::uint8_t>(raw) > max_value) {
        P p(c, field);
        c.fail(ErrorCode::Invalid, "unknown enum value " + std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(raw))));
    }
    return raw;
}

Value cvt_value(Ctx& c, const fb::Value* v, int depth);

std::vector<NamedValue> cvt_named(Ctx& c, const char* field, const flatbuffers::Vector<flatbuffers::Offset<fb::NamedValue>>* in, int depth) {
    std::vector<NamedValue> out;
    if (!in) return out;
    out.reserve(in->size());
    for (flatbuffers::uoffset_t i = 0; i < in->size(); ++i) {
        P p(c, field, static_cast<long>(i));
        const auto* nv = (*in)[i];
        NamedValue n;
        n.name = cvt_str(c, nv->name());
        {
            P pv(c, "value");
            n.value = cvt_value(c, nv->value(), depth);
        }
        out.push_back(std::move(n));
    }
    return out;
}

Value cvt_value(Ctx& c, const fb::Value* v, int depth) {
    Value r;
    if (!v) return r;  // absent => default Int 0
    if (depth > kMaxValueDepth) c.fail(ErrorCode::LimitExceeded, "value nesting deeper than 32");
    r.kind = static_cast<ValueKind>(static_cast<std::uint8_t>(cvt_enum(c, "kind", v->kind(), static_cast<std::uint8_t>(fb::ValueKind::Compound))));
    r.b = v->b();
    r.i = v->i();
    r.d = v->d();
    r.s = cvt_str(c, v->s());
    if (const auto* it = v->items()) {
        r.items.reserve(it->size());
        for (flatbuffers::uoffset_t i = 0; i < it->size(); ++i) {
            P p(c, "items", static_cast<long>(i));
            r.items.push_back(cvt_value(c, (*it)[i], depth + 1));
        }
    }
    r.fields = cvt_named(c, "fields", v->fields(), depth + 1);
    return r;
}

ValueKind vk(Ctx& c, const char* field, fb::ValueKind k) {
    return static_cast<ValueKind>(static_cast<std::uint8_t>(cvt_enum(c, field, k, static_cast<std::uint8_t>(fb::ValueKind::Compound))));
}

AttrDef cvt_attr_def(Ctx& c, const fb::AttrDef* d, int depth) {
    if (depth > kMaxAttrDefDepth) c.fail(ErrorCode::LimitExceeded, "attribute schema nesting deeper than 16");
    AttrDef r;
    r.name = cvt_str(c, d->name());
    r.kind = vk(c, "kind", d->kind());
    r.element_kind = vk(c, "element_kind", d->element_kind());
    if (const auto* dv = d->default_value()) {
        P p(c, "default_value");
        r.has_default = true;
        r.default_value = cvt_value(c, dv, 0);
    }
    if (const auto* ev = d->enum_values()) {
        for (flatbuffers::uoffset_t i = 0; i < ev->size(); ++i) r.enum_values.push_back(cvt_str(c, (*ev)[i]));
    }
    if (const auto* fl = d->fields()) {
        r.fields.reserve(fl->size());
        for (flatbuffers::uoffset_t i = 0; i < fl->size(); ++i) {
            P p(c, "fields", static_cast<long>(i));
            r.fields.push_back(cvt_attr_def(c, (*fl)[i], depth + 1));
        }
    }
    r.promoted = d->promoted();
    r.derived = cvt_str(c, d->derived());
    r.units = cvt_str(c, d->units());
    r.group = cvt_str(c, d->group());
    r.description = cvt_str(c, d->description());
    r.has_range = d->has_range();
    r.min = d->min();
    r.max = d->max();
    return r;
}

std::vector<AttrDef> cvt_attr_defs(Ctx& c, const flatbuffers::Vector<flatbuffers::Offset<fb::AttrDef>>* in) {
    std::vector<AttrDef> out;
    if (!in) return out;
    out.reserve(in->size());
    for (flatbuffers::uoffset_t i = 0; i < in->size(); ++i) {
        P p(c, "attributes", static_cast<long>(i));
        out.push_back(cvt_attr_def(c, (*in)[i], 0));
    }
    return out;
}

template <class E, class F>
E en(Ctx& c, const char* field, F raw, F max_enum) {
    return static_cast<E>(static_cast<std::uint8_t>(cvt_enum(c, field, raw, static_cast<std::uint8_t>(max_enum))));
}

Model convert(Ctx& c, const fb::Model* root) {
    Model m;
    m.format_major = root->format_major();
    m.format_minor = root->format_minor();
    m.name = cvt_str(c, root->name());
    m.description = cvt_str(c, root->description());

    if (const auto* v = root->node_models()) {
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "node_models", static_cast<long>(i));
            const auto* x = (*v)[i];
            NodeModel n;
            n.name = cvt_str(c, x->name());
            n.description = cvt_str(c, x->description());
            n.attributes = cvt_attr_defs(c, x->attributes());
            if (const auto* ms = x->modules()) {
                for (flatbuffers::uoffset_t j = 0; j < ms->size(); ++j) {
                    P pm(c, "modules", static_cast<long>(j));
                    const auto* y = (*ms)[j];
                    Module mo;
                    mo.name = cvt_str(c, y->name());
                    mo.kind = en<ModuleKind>(c, "kind", y->kind(), fb::ModuleKind::Other);
                    mo.process_model = cvt_str(c, y->process_model());
                    mo.attrs = cvt_named(c, "attrs", y->attrs(), 0);
                    mo.x = y->x();
                    mo.y = y->y();
                    mo.has_position = y->has_position();
                    // The version and the fields have to agree. A document that says it predates
                    // module positions and carries one was not written by any build of this
                    // product, so it is refused rather than quietly believed - the rule
                    // `kFsmEncodingVersion` lives by, transposed: FlatBuffers cannot tell an
                    // absent scalar from its default, so what is checkable is the other
                    // direction, a field that is SET where the version says it cannot be.
                    if (mo.has_position && m.format_minor < kModulePositionMinor) {
                        P pf(c, "has_position");
                        c.fail(ErrorCode::UnsupportedVersion,
                               "a module carries a position in a document that declares format "
                               "minor " + std::to_string(m.format_minor) +
                               ", which predates module positions");
                    }
                    n.modules.push_back(std::move(mo));
                }
            }
            if (const auto* cs = x->connections()) {
                for (flatbuffers::uoffset_t j = 0; j < cs->size(); ++j) {
                    P pc(c, "connections", static_cast<long>(j));
                    const auto* y = (*cs)[j];
                    Connection co;
                    co.name = cvt_str(c, y->name());
                    co.kind = en<ConnKind>(c, "kind", y->kind(), fb::ConnKind::StatWire);
                    co.src_module = cvt_str(c, y->src_module());
                    co.src_index = y->src_index();
                    co.dst_module = cvt_str(c, y->dst_module());
                    co.dst_index = y->dst_index();
                    co.src_stat = cvt_str(c, y->src_stat());
                    co.dst_stat = cvt_str(c, y->dst_stat());
                    n.connections.push_back(std::move(co));
                }
            }
            m.node_models.push_back(std::move(n));
        }
    }

    if (const auto* v = root->process_models()) {
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "process_models", static_cast<long>(i));
            const auto* x = (*v)[i];
            ProcessModel pm;
            pm.name = cvt_str(c, x->name());
            pm.description = cvt_str(c, x->description());
            pm.attributes = cvt_attr_defs(c, x->attributes());
            {
                P ps(c, "state_table");
                pm.state_table = x->state_table() ? cvt_value(c, x->state_table(), 0) : Value::compound({});
            }
            if (const auto* pf = x->packet_formats())
                for (flatbuffers::uoffset_t j = 0; j < pf->size(); ++j) pm.packet_formats.push_back(cvt_str(c, (*pf)[j]));
            pm.extensions = cvt_named(c, "extensions", x->extensions(), 0);
            m.process_models.push_back(std::move(pm));
        }
    }

    if (const auto* v = root->link_models()) {
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "link_models", static_cast<long>(i));
            const auto* x = (*v)[i];
            LinkModel l;
            l.name = cvt_str(c, x->name());
            l.kind = en<LinkKind>(c, "kind", x->kind(), fb::LinkKind::Radio);
            l.rate_bps = x->rate_bps();
            l.delay = SimTime::from_ps(x->delay_ps());
            l.error_kind = en<ErrorKind>(c, "error_kind", x->error_kind(), fb::ErrorKind::PacketErrorRate);
            l.error_rate = x->error_rate();
            l.attributes = cvt_attr_defs(c, x->attributes());
            m.link_models.push_back(std::move(l));
        }
    }

    if (const auto* v = root->packet_formats()) {
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "packet_formats", static_cast<long>(i));
            const auto* x = (*v)[i];
            PacketFormat pf;
            pf.name = cvt_str(c, x->name());
            pf.description = cvt_str(c, x->description());
            if (const auto* fl = x->fields()) {
                for (flatbuffers::uoffset_t j = 0; j < fl->size(); ++j) {
                    P pj(c, "fields", static_cast<long>(j));
                    const auto* y = (*fl)[j];
                    PacketField f;
                    f.name = cvt_str(c, y->name());
                    f.type = en<FieldType>(c, "type", y->type(), fb::FieldType::Packet);
                    f.bits = y->bits();
                    if (y->default_value()) {
                        P pd(c, "default_value");
                        f.has_default = true;
                        f.default_value = cvt_value(c, y->default_value(), 0);
                    }
                    f.format_ref = cvt_str(c, y->format_ref());
                    pf.fields.push_back(std::move(f));
                }
            }
            m.packet_formats.push_back(std::move(pf));
        }
    }

    if (const auto* v = root->subnets()) {
        m.subnets.reserve(v->size());
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            const auto* x = (*v)[i];
            Subnet s;
            s.name = cvt_str(c, x->name());
            s.parent = cvt_str(c, x->parent());
            s.x = x->x();
            s.y = x->y();
            m.subnets.push_back(std::move(s));
        }
    }

    if (const auto* v = root->nodes()) {
        m.nodes.reserve(v->size());
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "nodes", static_cast<long>(i));
            const auto* x = (*v)[i];
            Node n;
            n.name = cvt_str(c, x->name());
            n.subnet = cvt_str(c, x->subnet());
            n.node_model = cvt_str(c, x->node_model());
            n.x = x->x();
            n.y = x->y();
            n.attrs = cvt_named(c, "attrs", x->attrs(), 0);
            m.nodes.push_back(std::move(n));
        }
    }

    if (const auto* v = root->links()) {
        m.links.reserve(v->size());
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "links", static_cast<long>(i));
            const auto* x = (*v)[i];
            Link l;
            l.name = cvt_str(c, x->name());
            l.link_model = cvt_str(c, x->link_model());
            l.a = cvt_str(c, x->a());
            l.b = cvt_str(c, x->b());
            l.a_module = cvt_str(c, x->a_module());
            l.b_module = cvt_str(c, x->b_module());
            l.attrs = cvt_named(c, "attrs", x->attrs(), 0);
            m.links.push_back(std::move(l));
        }
    }

    if (const auto* v = root->scenarios()) {
        for (flatbuffers::uoffset_t i = 0; i < v->size(); ++i) {
            P p(c, "scenarios", static_cast<long>(i));
            const auto* x = (*v)[i];
            Scenario s;
            s.name = cvt_str(c, x->name());
            s.description = cvt_str(c, x->description());
            s.seed = x->seed();
            s.duration = SimTime::from_ps(x->duration_ps());
            if (const auto* ov = x->overrides()) {
                for (flatbuffers::uoffset_t j = 0; j < ov->size(); ++j) {
                    P pj(c, "overrides", static_cast<long>(j));
                    const auto* y = (*ov)[j];
                    Override o;
                    o.target_kind = en<TargetKind>(c, "target_kind", y->target_kind(), fb::TargetKind::Global);
                    o.target = cvt_str(c, y->target());
                    o.attr = cvt_str(c, y->attr());
                    {
                        P pv(c, "value");
                        o.value = cvt_value(c, y->value(), 0);
                    }
                    s.overrides.push_back(std::move(o));
                }
            }
            if (const auto* st = x->statistics()) {
                for (flatbuffers::uoffset_t j = 0; j < st->size(); ++j) {
                    P pj(c, "statistics", static_cast<long>(j));
                    const auto* y = (*st)[j];
                    StatSelection q;
                    q.scope = cvt_str(c, y->scope());
                    q.name = cvt_str(c, y->name());
                    q.mode = en<StatMode>(c, "mode", y->mode(), fb::StatMode::Disabled);
                    q.enabled = y->enabled();
                    s.statistics.push_back(std::move(q));
                }
            }
            m.scenarios.push_back(std::move(s));
        }
    }

    m.extensions = cvt_named(c, "extensions", root->extensions(), 0);
    return m;
}

}  // namespace

std::expected<Model, Error> load(std::span<const std::uint8_t> bytes) {
    try {
        if (bytes.size() > kMaxFileBytes) return std::unexpected(Error{ErrorCode::TooLarge, "", "file larger than 256 MiB"});
        if (bytes.size() < 12 || std::memcmp(bytes.data() + 4, "NLM", 3) != 0)
            return std::unexpected(Error{ErrorCode::NotNlm, "", "not an .nlm file (missing identifier)"});
        if (bytes[7] != '1')
            return std::unexpected(Error{ErrorCode::UnsupportedVersion, "", "unsupported .nlm major version (identifier NLM" + std::string(1, static_cast<char>(bytes[7])) + ")"});

        // The verifier checks absolute alignment; copy into an 8-aligned buffer when needed.
        std::vector<std::uint64_t> aligned;
        const std::uint8_t* data = bytes.data();
        if (reinterpret_cast<std::uintptr_t>(data) % 8 != 0) {
            aligned.resize((bytes.size() + 7) / 8);
            std::memcpy(aligned.data(), bytes.data(), bytes.size());
            data = reinterpret_cast<const std::uint8_t*>(aligned.data());
        }

        flatbuffers::Verifier::Options opt;
        opt.max_depth = 128;
        opt.max_tables = static_cast<flatbuffers::uoffset_t>(bytes.size() / 4 + 16);
        flatbuffers::Verifier verifier(data, bytes.size(), opt);
        if (!fb::VerifyModelBuffer(verifier))
            return std::unexpected(Error{ErrorCode::Malformed, "", "buffer failed structural verification (truncated or corrupt)"});

        const auto* root = fb::GetModel(data);
        if (root->format_major() != kFormatMajor)
            return std::unexpected(Error{ErrorCode::UnsupportedVersion, "format_major",
                                         "unsupported format major version " + std::to_string(root->format_major())});

        Ctx c;
        c.budget = static_cast<std::int64_t>(bytes.size()) * 2 + 65536;
        Model m = convert(c, root);
        if (auto v = validate(m); !v) return std::unexpected(v.error());
        return m;
    } catch (const Fail& f) {
        return std::unexpected(f.e);
    } catch (const std::bad_alloc&) {
        return std::unexpected(Error{ErrorCode::LimitExceeded, "", "out of memory"});
    }
}

std::expected<Model, Error> load_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return std::unexpected(Error{ErrorCode::Io, path, "cannot open for reading"});
    const auto size = f.tellg();
    if (size < 0) return std::unexpected(Error{ErrorCode::Io, path, "cannot determine file size"});
    if (static_cast<std::uint64_t>(size) > kMaxFileBytes) return std::unexpected(Error{ErrorCode::TooLarge, path, "file larger than 256 MiB"});
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(size));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), size);
    if (!f) return std::unexpected(Error{ErrorCode::Io, path, "read failed"});
    return load(buf);
}

}  // namespace netlab::model
