#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "netlab/rng/pdf_spec.hpp"

using namespace netlab::rng;

TEST_CASE("PdfSpec parses and round-trips") {
    auto s = PdfSpec::parse("  Exponential( 0.5 ) ");
    REQUIRE(s);
    REQUIRE(s->name == "exponential");
    REQUIRE(s->params == std::vector<double>{0.5});
    REQUIRE(s->to_string() == "exponential(0.5)");
    for (const char* t : {"constant(3)", "uniform(0,1)", "normal(-1.5,2)", "triangular(0,1,4)",
                          "discrete(1:0.25,5:0.75)", "discrete(1,2,3)", "pareto(1.5,100)"}) {
        auto p = PdfSpec::parse(t);
        REQUIRE(p);
        auto q = PdfSpec::parse(p->to_string());
        REQUIRE(q);
        REQUIRE(*p == *q);
    }
    REQUIRE(PdfSpec::parse("empirical(1:1,2:1)")->name == "discrete");
}

TEST_CASE("PdfSpec rejects malformed text") {
    for (const char* t : {"", "exponential", "exponential(", "exponential 0.5)", "normal(1,)", "normal(a,1)",
                          "normal(1 2)", "uniform(1:2,3:4)", "discrete(1:2,3)", "constant(nan)"})
        REQUIRE_FALSE(PdfSpec::parse(t));
}

TEST_CASE("Distribution validates parameters") {
    for (const char* t : {"bogus(1)", "exponential(0)", "exponential(1,2)", "exponential()", "uniform(2,1)",
                          "normal(0,-1)", "gamma(0,1)", "erlang(1.5,1)", "erlang(0,1)", "triangular(0,5,4)",
                          "poisson(-1)", "binomial(10,1.5)", "binomial(2.5,0.5)", "geometric(0)", "bernoulli(2)",
                          "discrete(0,0)", "discrete(1,-1)", "discrete()", "uniform_int(1.5,3)"})
        REQUIRE_FALSE(Distribution::parse(t));
    REQUIRE(Distribution::parse("exponential(0.5)"));
    REQUIRE(Distribution::parse("geometric(1)"));
}

TEST_CASE("Distribution sampling is reproducible and matches analytic moments") {
    auto d = Distribution::parse("erlang(3,2)");
    REQUIRE(d);
    REQUIRE(d->mean() == 6.0);
    REQUIRE(d->variance() == 12.0);
    Rng a(1, 2), b(1, 2);
    for (int i = 0; i < 100; ++i) REQUIRE(d->sample(a) == d->sample(b));

    auto c = Distribution::parse("constant(7)");
    REQUIRE(c->sample(a) == 7.0);
    REQUIRE(c->variance() == 0.0);

    auto disc = Distribution::parse("discrete(10:1,20:3)");
    REQUIRE(disc->mean() == 17.5);
    REQUIRE(std::fabs(disc->variance() - 18.75) < 1e-12);

    REQUIRE(std::isinf(Distribution::parse("pareto(1,1)")->mean()));
    REQUIRE(std::isinf(Distribution::parse("pareto(2,1)")->variance()));
}
