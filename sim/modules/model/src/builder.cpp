#include "netlab/model/io.hpp"

namespace netlab::model {

ModelBuilder::ModelBuilder(std::string name) { m_.name = std::move(name); }

ModelBuilder& ModelBuilder::description(std::string d) {
    m_.description = std::move(d);
    return *this;
}
ModelBuilder& ModelBuilder::node_model(NodeModel nm) {
    m_.node_models.push_back(std::move(nm));
    return *this;
}
ModelBuilder& ModelBuilder::process_model(ProcessModel pm) {
    m_.process_models.push_back(std::move(pm));
    return *this;
}
ModelBuilder& ModelBuilder::link_model(LinkModel lm) {
    m_.link_models.push_back(std::move(lm));
    return *this;
}
ModelBuilder& ModelBuilder::packet_format(PacketFormat pf) {
    m_.packet_formats.push_back(std::move(pf));
    return *this;
}
ModelBuilder& ModelBuilder::subnet(std::string name, std::string parent, double x, double y) {
    m_.subnets.push_back(Subnet{std::move(name), std::move(parent), x, y});
    return *this;
}
ModelBuilder& ModelBuilder::node(std::string name, std::string node_model, std::string subnet, double x, double y) {
    Node n;
    n.name = std::move(name);
    n.node_model = std::move(node_model);
    n.subnet = std::move(subnet);
    n.x = x;
    n.y = y;
    m_.nodes.push_back(std::move(n));
    return *this;
}
ModelBuilder& ModelBuilder::node_attr(const std::string& node, std::string attr, Value v) {
    for (auto& n : m_.nodes)
        if (n.name == node) {
            n.attrs.push_back(NamedValue{std::move(attr), std::move(v)});
            return *this;
        }
    deferred_errors_.push_back(Error{ErrorCode::Invalid, "node_attr", "unknown node '" + node + "'"});
    return *this;
}
ModelBuilder& ModelBuilder::link(std::string name, std::string link_model, std::string a, std::string b) {
    Link l;
    l.name = std::move(name);
    l.link_model = std::move(link_model);
    l.a = std::move(a);
    l.b = std::move(b);
    m_.links.push_back(std::move(l));
    return *this;
}
ModelBuilder& ModelBuilder::link_attr(const std::string& link, std::string attr, Value v) {
    for (auto& l : m_.links)
        if (l.name == link) {
            l.attrs.push_back(NamedValue{std::move(attr), std::move(v)});
            return *this;
        }
    deferred_errors_.push_back(Error{ErrorCode::Invalid, "link_attr", "unknown link '" + link + "'"});
    return *this;
}
ModelBuilder& ModelBuilder::scenario(Scenario s) {
    m_.scenarios.push_back(std::move(s));
    return *this;
}
ModelBuilder& ModelBuilder::extension(std::string name, Value v) {
    m_.extensions.push_back(NamedValue{std::move(name), std::move(v)});
    return *this;
}

std::expected<Model, Error> ModelBuilder::build() const {
    if (!deferred_errors_.empty()) return std::unexpected(deferred_errors_.front());
    if (auto v = validate(m_); !v) return std::unexpected(v.error());
    return m_;
}

}  // namespace netlab::model
