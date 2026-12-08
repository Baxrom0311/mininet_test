#include "netlab/rng/pdf_spec.hpp"

#include <charconv>
#include <cmath>
#include <limits>

namespace netlab::rng {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n')) s.remove_suffix(1);
    return s;
}

std::expected<double, Error> parse_number(std::string_view s) {
    s = trim(s);
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    double v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (s.empty() || ec != std::errc{} || p != s.data() + s.size() || !std::isfinite(v))
        return std::unexpected(Error{"invalid number: '" + std::string(s) + "'"});
    return v;
}

std::string fmt(double v) {
    char buf[64];
    const auto [p, ec] = std::to_chars(buf, buf + sizeof buf, v);
    return ec == std::errc{} ? std::string(buf, p) : std::string("nan");
}

struct Shape {
    const char* name;
    std::size_t nparams;
};
constexpr Shape kShapes[] = {
    {"constant", 1}, {"uniform", 2}, {"uniform_int", 2}, {"exponential", 1}, {"normal", 2},
    {"lognormal", 2}, {"gamma", 2}, {"erlang", 2}, {"weibull", 2}, {"pareto", 2},
    {"triangular", 3}, {"poisson", 1}, {"binomial", 2}, {"geometric", 1}, {"bernoulli", 1},
};

}  // namespace

std::expected<PdfSpec, Error> PdfSpec::parse(std::string_view text) {
    text = trim(text);
    const auto open = text.find('(');
    if (open == std::string_view::npos || text.empty() || text.back() != ')')
        return std::unexpected(Error{"expected name(args): '" + std::string(text) + "'"});
    PdfSpec spec;
    for (char c : trim(text.substr(0, open)))
        spec.name += static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    if (spec.name == "empirical") spec.name = "discrete";
    std::string_view args = trim(text.substr(open + 1, text.size() - open - 2));

    bool any_pair = false, any_plain = false;
    while (!args.empty()) {
        const auto comma = args.find(',');
        const std::string_view tok = trim(args.substr(0, comma));
        args = comma == std::string_view::npos ? std::string_view{} : args.substr(comma + 1);
        if (comma != std::string_view::npos && trim(args).empty())
            return std::unexpected(Error{"trailing comma"});
        const auto colon = tok.find(':');
        if (colon == std::string_view::npos) {
            auto v = parse_number(tok);
            if (!v) return std::unexpected(v.error());
            spec.params.push_back(*v);
            any_plain = true;
        } else {
            auto v = parse_number(tok.substr(0, colon));
            auto w = parse_number(tok.substr(colon + 1));
            if (!v) return std::unexpected(v.error());
            if (!w) return std::unexpected(w.error());
            spec.values.push_back(*v);
            spec.params.push_back(*w);
            any_pair = true;
        }
    }
    if (any_pair && any_plain) return std::unexpected(Error{"mixed 'v:w' and plain arguments"});
    if (any_pair && spec.name != "discrete")
        return std::unexpected(Error{"'v:w' arguments only valid for discrete"});
    return spec;
}

std::string PdfSpec::to_string() const {
    std::string out = name + "(";
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i) out += ",";
        if (!values.empty()) out += fmt(values[i]) + ":";
        out += fmt(params[i]);
    }
    return out + ")";
}

std::expected<Distribution, Error> Distribution::parse(std::string_view text) {
    auto spec = PdfSpec::parse(text);
    if (!spec) return std::unexpected(spec.error());
    return create(*spec);
}

std::expected<Distribution, Error> Distribution::create(const PdfSpec& spec) {
    auto fail = [&](const std::string& m) -> std::expected<Distribution, Error> {
        return std::unexpected(Error{spec.name + ": " + m});
    };
    const auto& p = spec.params;
    Kind kind{};
    if (spec.name == "discrete") {
        if (p.empty()) return fail("needs at least one weight");
        if (!spec.values.empty() && spec.values.size() != p.size()) return fail("value/weight mismatch");
        double total = 0;
        for (double w : p) {
            if (!(w >= 0)) return fail("weights must be >= 0");
            total += w;
        }
        if (!(total > 0) || !std::isfinite(total)) return fail("weights must have a positive finite sum");
        Distribution d(spec, Kind::Discrete);
        d.alias_ = AliasTable(p);
        return d;
    }
    static constexpr Kind kKinds[] = {Kind::Constant, Kind::Uniform, Kind::UniformInt, Kind::Exponential,
                                      Kind::Normal, Kind::Lognormal, Kind::Gamma, Kind::Erlang,
                                      Kind::Weibull, Kind::Pareto, Kind::Triangular, Kind::Poisson,
                                      Kind::Binomial, Kind::Geometric, Kind::Bernoulli};
    bool found = false;
    for (std::size_t i = 0; i < std::size(kShapes); ++i) {
        if (spec.name != kShapes[i].name) continue;
        if (!spec.values.empty()) return fail("unexpected 'v:w' arguments");
        if (p.size() != kShapes[i].nparams)
            return fail("expects " + std::to_string(kShapes[i].nparams) + " parameter(s), got " +
                        std::to_string(p.size()));
        kind = kKinds[i];
        found = true;
        break;
    }
    if (!found) return fail("unknown distribution");

    switch (kind) {
        case Kind::Constant: break;
        case Kind::Uniform:
            if (!(p[0] <= p[1])) return fail("requires lo <= hi");
            break;
        case Kind::UniformInt:
            if (!(p[0] <= p[1]) || p[0] != std::floor(p[0]) || p[1] != std::floor(p[1]) ||
                std::fabs(p[0]) > 9e15 || std::fabs(p[1]) > 9e15)
                return fail("requires integers lo <= hi (|x| <= 9e15)");
            break;
        case Kind::Exponential:
            if (!(p[0] > 0)) return fail("mean must be > 0");
            break;
        case Kind::Normal:
        case Kind::Lognormal:
            if (!(p[1] >= 0)) return fail("sigma must be >= 0");
            break;
        case Kind::Gamma:
        case Kind::Weibull:
        case Kind::Pareto:
            if (!(p[0] > 0) || !(p[1] > 0)) return fail("shape and scale must be > 0");
            break;
        case Kind::Erlang:
            if (!(p[0] >= 1) || p[0] != std::floor(p[0]) || p[0] > 4e9 || !(p[1] > 0))
                return fail("requires integer k >= 1 and scale > 0");
            break;
        case Kind::Triangular:
            if (!(p[0] <= p[1] && p[1] <= p[2])) return fail("requires lo <= mode <= hi");
            break;
        case Kind::Poisson:
            if (!(p[0] >= 0) || p[0] > 1e9) return fail("mean must be in [0, 1e9]");
            break;
        case Kind::Binomial:
            if (!(p[0] >= 0) || p[0] != std::floor(p[0]) || p[0] > 9e15 || !(p[1] >= 0 && p[1] <= 1))
                return fail("requires integer n >= 0 and p in [0,1]");
            break;
        case Kind::Geometric:
            if (!(p[0] > 0 && p[0] <= 1)) return fail("p must be in (0,1]");
            break;
        case Kind::Bernoulli:
            if (!(p[0] >= 0 && p[0] <= 1)) return fail("p must be in [0,1]");
            break;
        case Kind::Discrete: break;
    }
    return Distribution(spec, kind);
}

double Distribution::sample(Rng& r) const {
    const auto& p = spec_.params;
    switch (kind_) {
        case Kind::Constant: return p[0];
        case Kind::Uniform: return uniform_real(r, p[0], p[1]);
        case Kind::UniformInt:
            return static_cast<double>(r.uniform_int(static_cast<std::int64_t>(p[0]), static_cast<std::int64_t>(p[1])));
        case Kind::Exponential: return exponential(r, p[0]);
        case Kind::Normal: return normal(r, p[0], p[1]);
        case Kind::Lognormal: return lognormal(r, p[0], p[1]);
        case Kind::Gamma: return gamma(r, p[0], p[1]);
        case Kind::Erlang: return erlang(r, static_cast<unsigned>(p[0]), p[1]);
        case Kind::Weibull: return weibull(r, p[0], p[1]);
        case Kind::Pareto: return pareto(r, p[0], p[1]);
        case Kind::Triangular: return triangular(r, p[0], p[1], p[2]);
        case Kind::Poisson: return static_cast<double>(poisson(r, p[0]));
        case Kind::Binomial: return static_cast<double>(binomial(r, static_cast<std::int64_t>(p[0]), p[1]));
        case Kind::Geometric: return static_cast<double>(geometric(r, p[0]));
        case Kind::Bernoulli: return bernoulli(r, p[0]) ? 1.0 : 0.0;
        case Kind::Discrete: {
            const std::size_t i = alias_.sample(r);
            return spec_.values.empty() ? static_cast<double>(i) : spec_.values[i];
        }
    }
    return 0.0;
}

double Distribution::mean() const {
    const auto& p = spec_.params;
    switch (kind_) {
        case Kind::Constant: return p[0];
        case Kind::Uniform:
        case Kind::UniformInt: return 0.5 * (p[0] + p[1]);
        case Kind::Exponential: return p[0];
        case Kind::Normal: return p[0];
        case Kind::Lognormal: return std::exp(p[0] + 0.5 * p[1] * p[1]);
        case Kind::Gamma: return p[0] * p[1];
        case Kind::Erlang: return p[0] * p[1];
        case Kind::Weibull: return p[1] * std::tgamma(1.0 + 1.0 / p[0]);
        case Kind::Pareto: return p[0] > 1 ? p[0] * p[1] / (p[0] - 1) : kInf;
        case Kind::Triangular: return (p[0] + p[1] + p[2]) / 3.0;
        case Kind::Poisson: return p[0];
        case Kind::Binomial: return p[0] * p[1];
        case Kind::Geometric: return (1 - p[0]) / p[0];
        case Kind::Bernoulli: return p[0];
        case Kind::Discrete: {
            double t = 0, m = 0;
            for (std::size_t i = 0; i < p.size(); ++i) {
                t += p[i];
                m += p[i] * (spec_.values.empty() ? static_cast<double>(i) : spec_.values[i]);
            }
            return m / t;
        }
    }
    return 0.0;
}

double Distribution::variance() const {
    const auto& p = spec_.params;
    switch (kind_) {
        case Kind::Constant: return 0.0;
        case Kind::Uniform: return (p[1] - p[0]) * (p[1] - p[0]) / 12.0;
        case Kind::UniformInt: return ((p[1] - p[0] + 1) * (p[1] - p[0] + 1) - 1) / 12.0;
        case Kind::Exponential: return p[0] * p[0];
        case Kind::Normal: return p[1] * p[1];
        case Kind::Lognormal: return (std::exp(p[1] * p[1]) - 1.0) * std::exp(2 * p[0] + p[1] * p[1]);
        case Kind::Gamma: return p[0] * p[1] * p[1];
        case Kind::Erlang: return p[0] * p[1] * p[1];
        case Kind::Weibull: {
            const double g1 = std::tgamma(1.0 + 1.0 / p[0]);
            return p[1] * p[1] * (std::tgamma(1.0 + 2.0 / p[0]) - g1 * g1);
        }
        case Kind::Pareto:
            return p[0] > 2 ? p[1] * p[1] * p[0] / ((p[0] - 1) * (p[0] - 1) * (p[0] - 2)) : kInf;
        case Kind::Triangular: {
            const double a = p[0], b = p[2], c = p[1];
            return (a * a + b * b + c * c - a * b - a * c - b * c) / 18.0;
        }
        case Kind::Poisson: return p[0];
        case Kind::Binomial: return p[0] * p[1] * (1 - p[1]);
        case Kind::Geometric: return (1 - p[0]) / (p[0] * p[0]);
        case Kind::Bernoulli: return p[0] * (1 - p[0]);
        case Kind::Discrete: {
            const double m = mean();
            double t = 0, v = 0;
            for (std::size_t i = 0; i < p.size(); ++i) {
                const double x = spec_.values.empty() ? static_cast<double>(i) : spec_.values[i];
                t += p[i];
                v += p[i] * (x - m) * (x - m);
            }
            return v / t;
        }
    }
    return 0.0;
}

}  // namespace netlab::rng
