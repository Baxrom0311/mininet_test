#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>

#include "netlab/results/reader.hpp"
#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab;
using namespace netlab::results;
using Catch::Approx;

// Wall-clock is used here only to measure throughput, never to influence results.
TEST_CASE("10M-sample vector: write/read throughput and exact content") {
    TempDir td;
    constexpr std::uint64_t N = 10'000'000;
    auto t0 = std::chrono::steady_clock::now();
    {
        auto w = RunWriter::create(td / "big", RunMeta{});
        auto v = w->open_vector("n", "x");
        REQUIRE(v.has_value());
        for (std::uint64_t i = 0; i < N; ++i) (*v)->record(SimTime::from_ns(static_cast<std::int64_t>(i)), static_cast<double>(i % 1000));
        REQUIRE(w->close().has_value());
    }
    auto t1 = std::chrono::steady_clock::now();

    auto path = td / "big/vectors" / (escape_file_name("n", "x") + ".bin");
    auto v = VectorReader::open(path);
    REQUIRE(v.has_value());
    REQUIRE(v->complete());
    REQUIRE(v->size() == N);
    double sum = 0;
    std::int64_t last_t = -1;
    bool monotonic = true;
    for (std::size_t c = 0; c < v->chunk_count(); ++c) {
        for (auto t : v->chunk_times_ps(c)) {
            monotonic = monotonic && t > last_t;
            last_t = t;
        }
        for (double x : v->chunk_values(c)) sum += x;
    }
    auto t2 = std::chrono::steady_clock::now();
    REQUIRE(monotonic);
    REQUIRE(last_t == SimTime::from_ns(static_cast<std::int64_t>(N - 1)).ps());
    REQUIRE(sum == Approx(static_cast<double>(N / 1000) * 499500.0));
    REQUIRE(v->at(N - 1).second == static_cast<double>((N - 1) % 1000));
    REQUIRE(v->verify().has_value());
    auto t3 = std::chrono::steady_clock::now();

    auto secs = [](auto a, auto b) { return std::chrono::duration<double>(b - a).count(); };
    double wr = static_cast<double>(N) / secs(t0, t1), rd = static_cast<double>(N) / secs(t1, t2);
    std::printf("[results] write %.1f Msamples/s, zero-copy scan %.1f Msamples/s, verify %.2fs\n", wr / 1e6, rd / 1e6, secs(t2, t3));
    // Deliberately loose bounds (must hold even under ASan+UBSan on a busy CI box).
    REQUIRE(wr > 3.0e5);
    REQUIRE(rd > 2.0e6);
}
