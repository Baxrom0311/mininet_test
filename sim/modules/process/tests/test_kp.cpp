// KP layer: context rules, distributions, utilities, attributes, topology, packet fields, ICIs,
// subqueue KPs, results output.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "netlab/results/reader.hpp"
#include "testnet.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::kp;
using namespace netlab::process::testing;
using Catch::Approx;

TEST_CASE("KPs outside an invocation report NoContext; unimplemented ones say so") {
    CHECK(!op_kp_in_context());
    CHECK(op_kp_module() == nullptr);
    CHECK(op_sim_time().error() == KpError::NoContext);
    CHECK(op_id_self().error() == KpError::NoContext);
    CHECK(op_pk_create(8).error() == KpError::NoContext);
    CHECK(op_intrpt_type().error() == KpError::NoContext);
    CHECK(op_stat_reg("A.B", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).error() == KpError::NoContext);
    CHECK(op_pro_self().error() == KpError::NoContext);
    CHECK(op_sar_buf_create().error() == KpError::Unimplemented);
    CHECK(op_stat_obj_reg(0, "A.B", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).error() == KpError::NoContext);
    CHECK(op_prg_pmo_alloc().error() == KpError::Unimplemented);
    CHECK(op_ima_obj_pos_get().error() == KpError::Unimplemented);
    CHECK(op_dist_qwait_est().error() == KpError::Unimplemented);
    CHECK(!op_sim_debug());
}

TEST_CASE("op_dist_load maps OPNET names and argument order onto rng distributions") {
    auto n = *op_dist_load("normal", 3.0, 4.0);  // variance 4 -> stddev 2
    CHECK(n.spec().name == "normal");
    CHECK(n.spec().params == std::vector<double>{3.0, 2.0});
    CHECK(n.mean() == Approx(3.0));
    CHECK(n.variance() == Approx(4.0));
    // OPNET's lognormal arguments are the mean and variance OF THE OUTCOME, and
    // oms_dist_support.ex.c:1087-1103 converts them into the underlying normal's parameters. These
    // assertions are on mean() and variance(), which `rng` computes for the outcome -- so they
    // check the thing the reference's arguments name, not an arithmetic restatement of the
    // conversion. Until 2026-12-18 the pair was passed through unconverted (finding N1) and
    // lognormal(1, 1) had an outcome mean of 4.48169.
    auto ln = *op_dist_load("lognormal", 1.0, 1.0);
    CHECK(ln.spec().name == "lognormal");
    CHECK(ln.mean() == Approx(1.0));
    CHECK(ln.variance() == Approx(1.0));
    auto ln2 = *op_dist_load("lognormal", 0.01, 0.0001);  // the 101x case
    CHECK(ln2.mean() == Approx(0.01));
    CHECK(ln2.variance() == Approx(0.0001));
    auto ln3 = *op_dist_load("lognormal", 2.0, 0.5);
    CHECK(ln3.mean() == Approx(2.0));
    CHECK(ln3.variance() == Approx(0.5));
    // A variance of zero is a degenerate lognormal: sigma 0, mu log(mean), every outcome the mean.
    auto ln4 = *op_dist_load("lognormal", 5.0, 0.0);
    CHECK(ln4.mean() == Approx(5.0));
    CHECK(ln4.variance() == Approx(0.0));
    // A mean of exactly zero takes the reference's own special case
    // (oms_dist_support.ex.c:1088-1092): both parameters are 0, so every outcome is exp(0) = 1.
    // Reproduced rather than corrected.
    auto ln5 = *op_dist_load("lognormal", 0.0, 4.0);
    CHECK(ln5.spec().params == std::vector<double>{0.0, 0.0});
    CHECK(ln5.mean() == Approx(1.0));
    // A negative mean would make log(mean) a NaN. The reference does not guard it; we refuse,
    // consistently with the negative-variance test the reference also lacks.
    CHECK_FALSE(op_dist_load("lognormal", -1.0, 1.0));
    CHECK_FALSE(op_dist_load("lognormal", 1.0, -1.0));
    // And the same thing measured rather than computed, so the whole path is covered and not only
    // the analytic moment. 50k draws is far more than enough to tell 1.0 from the 4.48169 the
    // unconverted pair produced: that is a 348 % error against a 5 % tolerance. Measured at 4M
    // draws in an optimised build the mean is 1.00041.
    {
        netlab::rng::Rng r(12345);
        double sum = 0;
        constexpr int kDraws = 50000;
        for (int i = 0; i < kDraws; ++i) sum += ln.sample(r);
        CHECK(sum / kDraws == Approx(1.0).epsilon(0.05));
    }

    auto e = *op_dist_load("erlang", 0.5, 3.0);  // scale 0.5, shape 3 -> mean 1.5
    CHECK(e.mean() == Approx(1.5));
    auto g = *op_dist_load("gamma", 2.0, 5.0);  // scale 2, shape 5 -> mean 10
    CHECK(g.mean() == Approx(10.0));
    auto p = *op_dist_load("pareto", 1.0, 3.0);  // location 1, shape 3 -> mean 1.5
    CHECK(p.mean() == Approx(1.5));
    auto t = *op_dist_load("triangular", 0.0, 6.0);  // symmetric -> mean 3
    CHECK(t.mean() == Approx(3.0));
    auto u = *op_dist_load_from_string("uniform (10, 100)");
    CHECK(u.mean() == Approx(55.0));
    auto c = *op_dist_load_from_string("constant (1024)");
    CHECK(c.mean() == Approx(1024.0));
    auto x = *op_dist_load_from_string("  Exponential(0.25)  ");
    CHECK(x.mean() == Approx(0.25));
    CHECK(!op_dist_load("chi_square", 1, 0));
    CHECK(!op_dist_load_from_string("NONE"));
    CHECK(!op_dist_load_from_string("exponential (abc)"));
    CHECK(!op_dist_load("normal", 0, -1));
    CHECK(!op_dist_load("uniform", 5, 1));
}

TEST_CASE("op_prg lists, memory and string utilities") {
    auto l = op_prg_list_create();
    int a = 1, b = 2, c = 3, d = 4;
    REQUIRE(op_prg_list_insert(*l, &a, OPC_LISTPOS_TAIL));
    REQUIRE(op_prg_list_insert(*l, &b, OPC_LISTPOS_HEAD));
    REQUIRE(op_prg_list_insert(*l, &c, 1));
    CHECK(op_prg_list_size(*l) == 3);
    CHECK(*op_prg_list_access(*l, OPC_LISTPOS_HEAD) == &b);
    CHECK(*op_prg_list_access(*l, 1) == &c);
    CHECK(*op_prg_list_access(*l, OPC_LISTPOS_TAIL) == &a);
    CHECK(!op_prg_list_access(*l, 3));
    CHECK(!op_prg_list_insert(*l, &d, 9));
    CHECK(*op_prg_list_elem_find(*l, &c) == 1);
    CHECK(op_prg_list_elem_find(*l, &d).error() == KpError::NotFound);
    CHECK(*op_prg_list_remove(*l, 1) == &c);
    CHECK(op_prg_list_size(*l) == 2);
    auto cmp = [](const void* x, const void* y) {
        return *static_cast<const int*>(x) - *static_cast<const int*>(y);
    };
    REQUIRE(op_prg_list_insert_sorted(*l, &d, cmp));  // b(2) a(1) -> insert 4 before nothing: tail
    REQUIRE(op_prg_list_insert_sorted(*l, &c, cmp));  // 3 goes before 4
    REQUIRE(op_prg_list_sort(*l, cmp));
    std::vector<int> vals;
    for (int i = 0; i < op_prg_list_size(*l); ++i) vals.push_back(*static_cast<int*>(*op_prg_list_access(*l, i)));
    CHECK(vals == std::vector<int>{1, 2, 3, 4});
    auto l2 = op_prg_list_create();
    REQUIRE(op_prg_list_elems_copy(*l, *l2));
    CHECK(op_prg_list_size(*l2) == 4);
    op_prg_list_free(*l);
    CHECK(op_prg_list_size(*l) == 0);
    CHECK(a == 1);  // elements untouched

    void* m = op_prg_mem_alloc(16);
    REQUIRE(m != nullptr);
    CHECK(static_cast<unsigned char*>(m)[15] == 0);
    const char src[16] = "hello";
    op_prg_mem_copy(m, src, 16);
    void* copy = op_prg_mem_copy_create(m, 16);
    CHECK(std::string(static_cast<char*>(copy)) == "hello");
    op_prg_mem_free(copy);
    op_prg_mem_free(m);
    CHECK(op_prg_str_decomp("  a bb\tccc\n") == std::vector<std::string>{"a", "bb", "ccc"});
    CHECK(op_prg_str_decomp("1,2,,3", ",") == std::vector<std::string>{"1", "2", "3"});
    auto r = *op_prg_random_gen_create(5);
    for (int i = 0; i < 100; ++i) {
        const auto v = op_prg_random_integer_gen(r, 10);
        CHECK((v >= 0 && v < 10));
    }
    CHECK(op_prg_random_integer_gen(r, 0) == 0);
}

TEST_CASE("attribute value conversions") {
    CHECK(*attr_as_double(AttrValue{std::string("9,600")}) == 9600.0);
    CHECK(*attr_as_int(AttrValue{std::string(" 42 ")}) == 42);
    // symbolic values do not parse generically: they resolve through the attribute's own symbols
    CHECK(!attr_as_double(AttrValue{std::string("Infinity")}).has_value());
    CHECK(!attr_as_double(AttrValue{std::string("abc")}));
    CHECK(*attr_as_int(AttrValue{2.9}) == 2);
    CHECK(*attr_as_objid(AttrValue{std::int64_t{7}}) == 7u);
    CHECK(!attr_as_objid(AttrValue{std::int64_t{-1}}));
    CHECK(!attr_as_objid(AttrValue{1.5}));
    CHECK(attr_to_string(AttrValue{std::int64_t{3}}) == "3");
    CHECK(attr_to_string(AttrValue{ObjId{4}}) == "objid:4");
    MapAttrStore s;
    s.set(1, "x", AttrValue{1.5});
    CHECK(s.exists(1, "x"));
    CHECK(!s.exists(2, "x"));
    CHECK(std::get<double>(*s.get(1, "x")) == 1.5);
}

TEST_CASE("attributes, topology and ids seen from inside a process") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    add_scripted(net, "b");
    const ObjId node = *net.add_node("router");
    ModuleAttrs ma;
    ma.process_model = "a";
    const ObjId am = *net.add_module(node, "ip", ModuleKind::Processor, ma);
    ModuleAttrs mb;
    mb.process_model = "b";
    mb.subqueues = 3;
    const ObjId bm = *net.add_module(node, "q", ModuleKind::Queue, mb);
    const ObjId cm = *net.add_module(node, "x", ModuleKind::Processor, mb);
    const ObjId s1 = *net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0});
    const ObjId s2 = *net.add_stream(bm, am, StreamAttrs{.src_index = 0, .dest_index = 0});
    const ObjId s3 = *net.add_stream(cm, am, StreamAttrs{.src_index = 0, .dest_index = 1});
    const ObjId w1 = *net.add_statwire(bm, am, StatwireAttrs{.src_stat = "Q.Len", .dest_index = 0});
    const ObjId comp = *net.add_compound(am, "Timers");
    const ObjId row0 = *net.add_row(comp);
    const ObjId row1 = *net.add_row(comp);
    net.set_attr(am, "Hello Interval", AttrValue{10.0});
    net.set_attr(am, "Mode", AttrValue{std::string("enabled")});
    net.set_attr(am, "Count", AttrValue{std::string("9,600")});
    net.set_attr(row1, "Dead", AttrValue{std::int64_t{40}});
    net.set_sim_attr("duration", AttrValue{100.0});
    struct Seen {
        ObjId self = kInvalidObjId, parent = kInvalidObjId, timers = kInvalidObjId, row1 = kInvalidObjId;
        int rows = -1, out_streams = -1, in_streams = -1, through = -1, in_wires = -1;
        ObjId out0 = kInvalidObjId, far = kInvalidObjId, by_name = kInvalidObjId, q_obj = kInvalidObjId;
        int subq_children = -1, nodes = -1, dead = -1;
        double hello = 0, count = 0, duration = 0;
        bool mode = false, exists = false, missing = false, hname_ok = false, type_ok = false, set_ok = false;
        bool bad_obj = false, dim_int = false;
    } seen;
    a->on_init = [&](Process&) {
        seen.self = *op_id_self();
        seen.parent = *op_topo_parent(seen.self);
        seen.timers = *op_ima_obj_attr_get_objid(seen.self, "Timers");
        seen.rows = *op_topo_child_count(seen.timers, OPC_OBJTYPE_GENERIC);
        seen.row1 = *op_topo_child(seen.timers, OPC_OBJTYPE_GENERIC, 1);
        REQUIRE(op_ima_obj_attr_get(seen.row1, "Dead", seen.dead));
        REQUIRE(op_ima_obj_attr_get(seen.self, "Hello Interval", seen.hello));
        REQUIRE(op_ima_obj_attr_get(seen.self, "Mode", seen.mode));
        REQUIRE(op_ima_obj_attr_get(seen.self, "Count", seen.count));
        REQUIRE(op_ima_sim_attr_get("duration", seen.duration));
        seen.exists = *op_ima_obj_attr_exists(seen.self, "Mode");
        seen.missing = op_ima_obj_attr_get_dbl(seen.self, "nope").error() == KpError::NotFound;
        seen.set_ok = op_ima_obj_attr_set_dbl(seen.self, "Hello Interval", 11.0).has_value() &&
                      *op_ima_obj_attr_get_dbl(seen.self, "Hello Interval") == 11.0;
        seen.out_streams = *op_topo_assoc_count(seen.self, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM);
        seen.in_streams = *op_topo_assoc_count(seen.self, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM);
        seen.through = *op_topo_assoc_count(seen.self, OPC_TOPO_ASSOC_THROUGH, OPC_OBJTYPE_STRM);
        seen.in_wires = *op_topo_assoc_count(seen.self, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STATWIRE);
        seen.out0 = *op_topo_assoc(seen.self, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM, 0);
        seen.far = *op_topo_connect(seen.out0, seen.self);
        seen.by_name = *op_id_from_name(seen.parent, OPC_OBJTYPE_QUEUE, "q");
        seen.q_obj = *op_topo_object(OPC_OBJTYPE_QUEUE, 0);
        seen.subq_children = *op_topo_child_count(seen.by_name, OPC_OBJTYPE_SUBQ);
        seen.nodes = *op_topo_object_count(OPC_OBJTYPE_NODE_FIX);
        seen.hname_ok = *op_ima_obj_hname_get(seen.self) == "router.ip";
        seen.type_ok = *op_id_to_type(seen.self) == ObjType::Processor && *op_id_to_type(seen.by_name) == ObjType::Queue;
        seen.bad_obj = op_id_to_type(9999).error() == KpError::InvalidObject && !*op_id_check(9999) && *op_id_check(seen.self);
        seen.dim_int = op_ima_obj_attr_get_int32(seen.self, "Mode").error() == KpError::TypeMismatch;
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(net.errors().empty());
    CHECK(seen.self == am);
    CHECK(seen.parent == node);
    CHECK(seen.timers == comp);
    CHECK(seen.rows == 2);
    CHECK(seen.row1 == row1);
    CHECK(seen.dead == 40);
    CHECK(seen.hello == 10.0);
    CHECK(seen.mode);
    CHECK(seen.count == 9600.0);
    CHECK(seen.duration == 100.0);
    CHECK(seen.exists);
    CHECK(seen.missing);
    CHECK(seen.set_ok);
    CHECK(seen.out_streams == 1);
    CHECK(seen.in_streams == 2);
    CHECK(seen.through == 3);
    CHECK(seen.in_wires == 1);
    CHECK(seen.out0 == s1);
    CHECK(seen.far == bm);
    CHECK(seen.by_name == bm);
    CHECK(seen.q_obj == bm);
    CHECK(seen.subq_children == 3);
    CHECK(seen.nodes == 1);
    CHECK(seen.hname_ok);
    CHECK(seen.type_ok);
    CHECK(seen.bad_obj);
    CHECK(seen.dim_int);
    CHECK(net.hname(row0) == "router.ip.Timers.row_0");
    CHECK(net.stream(s2)->from == bm);
    CHECK(net.stream(s3)->attrs.dest_index == 1);
    CHECK(net.statwire(w1)->attrs.src_stat == "Q.Len");
    CHECK(net.model_json("a").has_value());
    CHECK(net.model_json("zz").error() == KpError::NotFound);
}

TEST_CASE("packet field KPs, encapsulation, priority and stamps") {
    Network net({.seed = 1});
    REQUIRE(net.formats().add(packet::FormatDef{
        "hdr", {packet::FieldDef::uint_("src", 16), packet::FieldDef::int_("ttl", 8), packet::FieldDef::real("w"),
                packet::FieldDef::string("name"), packet::FieldDef::packet("data")}}));
    auto a = add_scripted(net, "a");
    const ObjId am = add_proc(net, "n", "a", "a");
    std::vector<int> failed;
    auto check = [&](bool c, int line) {
        if (!c) failed.push_back(line);
    };
#define check(c) check((c), __LINE__)
    a->on_init = [&](Process&) {
        auto pk = *op_pk_create_fmt("hdr");
        check(*op_pk_format(pk) == "hdr");
        check(*op_pk_total_size_get(pk) == 16 + 8 + 64);
        check(op_pk_nfd_set_int32(pk, "src", 500).has_value());
        check(op_pk_nfd_set_int32(pk, "ttl", -3).has_value());
        check(op_pk_nfd_set_dbl(pk, "w", 1.25).has_value());
        check(op_pk_nfd_set(pk, "name", packet::Value{std::in_place_index<3>, std::string("ab")}).has_value());
        check(!op_pk_nfd_set_int32(pk, "src", -1).has_value());        // unsigned field
        check(!op_pk_nfd_set_dbl(pk, "src", 1.0).has_value());         // type mismatch
        check(op_pk_nfd_set_int32(pk, "zzz", 1).error() == KpError::NotFound);
        check(*op_pk_nfd_get_int32(pk, "src") == 500);
        check(*op_pk_nfd_get_int64(pk, "ttl") == -3);
        check(*op_pk_nfd_get_dbl(pk, "w") == 1.25);
        check(*op_pk_nfd_get_dbl(pk, "src") == 500.0);
        check(*op_pk_nfd_is_set(pk, "name") && !*op_pk_nfd_is_set(pk, "data"));
        check(*op_pk_nfd_exists(pk, "ttl") && !*op_pk_nfd_exists(pk, "nope"));
        check(*op_pk_nfd_size(pk, "name") == 16 && *op_pk_nfd_size(pk, "src") == 16);
        check(*op_pk_nfd_type(pk, "w") == packet::FieldKind::Double);
        check(*op_pk_nfd_name_to_index(pk, "ttl") == 1);
        check(*op_pk_fd_max_index(pk) == 4);
        check(*op_pk_fd_size(pk, 2) == 64);
        auto inner = *op_pk_create(100);
        const auto inner_id = inner.id();
        check(op_pk_nfd_set_pkt(pk, "data", inner).has_value());
        check(*op_pk_nfd_size(pk, "data") == 100);
        check((*op_pk_nfd_access_pkt(pk, "data")).id() == inner_id);
        auto taken = *op_pk_nfd_get_pkt(pk, "data");
        check(taken.id() == inner_id && !*op_pk_nfd_is_set(pk, "data"));
        check(op_pk_nfd_strip(pk, "name").has_value() && !*op_pk_nfd_is_set(pk, "name"));
        // payload encapsulation
        auto outer = *op_pk_create(40);
        check(op_pk_encap(outer, std::move(taken)).has_value());
        check(*op_pk_total_size_get(outer) == 140);
        check((*op_pk_encap_pk_access(outer))->id() == inner_id);
        // K4/K10: the bulk size is now its own slot, and op_pk_total_size_set solves for the
        // structural override and clears the bulk, so the total is 150 and the bulk is 0.
        check(op_pk_total_size_set(outer, 150).has_value() && *op_pk_total_size_get(outer) == 150);
        check(*op_pk_bulk_size_get(outer) == 0);
        // The same call on a formatted packet ADDS bulk to the fields rather than replacing them.
        auto bulky = *op_pk_create(0);
        check(op_pk_bulk_size_set(bulky, 320).has_value() && *op_pk_bulk_size_get(bulky) == 320 &&
              *op_pk_total_size_get(bulky) == 320);
        check(!op_pk_total_size_set(outer, 10).has_value());
        auto back = *op_pk_decap(outer);
        check(back.id() == inner_id && *op_pk_total_size_get(outer) == 50 && !op_pk_decap(outer).has_value());
        // copies, ids, priority, stamp
        check(op_pk_priority_set(outer, 7.5).has_value() && *op_pk_priority_get(outer) == 7.5);
        check(op_pk_stamp(outer).has_value() && *op_pk_stamp_mod_get(outer) == am && *op_pk_stamp_time_get(outer) == SimTime{});
        check(*op_pk_creation_mod_get(outer) == am);
        auto cp = *op_pk_copy(outer);
        check(cp.id() != outer.id() && *op_pk_priority_get(cp) == 7.5 && *op_pk_tree_id(cp) == outer.id());
        check(!op_pk_stamp_time_get(back).has_value());
        // ICI on a packet
        auto ici = packet::Ici{};
        check(op_pk_ici_set(outer, ici).has_value() && *op_pk_ici_get(outer) != nullptr && *op_pk_ici_get(back) == nullptr);
        check(op_pk_print(outer).has_value());
        check(op_pk_destroy(outer).has_value() && !outer.valid() && !op_pk_destroy(outer).has_value());
        // attributes belong to the packet body, so destroying a packet takes them with it and a
        // new packet starts from the defaults (no network-wide table that could keep them alive)
        auto fresh = *op_pk_create(8);
        check(*op_pk_priority_get(fresh) == 0.0 && !op_pk_stamp_mod_get(fresh).has_value() &&
              *op_pk_creation_mod_get(fresh) == am);
        (void)op_pk_destroy(fresh);
        check(op_pk_create_fmt("missing").error() == KpError::InvalidFormat);
        (void)op_pk_destroy(pk);
        (void)op_pk_destroy(cp);
        (void)op_pk_destroy(back);
    };
#undef check
    REQUIRE(net.run_until(sec(1)));
    INFO("failed check lines: " << [&] { std::string t; for (int l : failed) t += std::to_string(l) + " "; return t; }());
    CHECK(failed.empty());
    CHECK(net.errors().empty());
}

TEST_CASE("ICI attribute KPs") {
    Network net({.seed = 1});
    REQUIRE(net.formats().add(packet::FormatDef{"ic", {packet::FieldDef::int_("n", 32), packet::FieldDef::real("v"),
                                                        packet::FieldDef::string("s"), packet::FieldDef::uint_("p", 64)}}));
    auto a = add_scripted(net, "a");
    add_proc(net, "n", "a", "a");
    std::vector<int> failed;
    auto check = [&](bool c, int line) {
        if (!c) failed.push_back(line);
    };
#define check(c) check((c), __LINE__)
    int target = 0;
    a->on_init = [&](Process&) {
        auto ici = *op_ici_create("ic");
        check(*op_ici_format(ici) == "ic");
        check(op_ici_attr_set_int32(ici, "n", -9).has_value() && *op_ici_attr_get_int32(ici, "n") == -9);
        check(op_ici_attr_set_int64(ici, "n", 12).has_value() && *op_ici_attr_get_int64(ici, "n") == 12);
        check(op_ici_attr_set_dbl(ici, "v", 0.5).has_value() && *op_ici_attr_get_dbl(ici, "v") == 0.5);
        check(op_ici_attr_set_str(ici, "s", "hi").has_value() && *op_ici_attr_get_str(ici, "s") == "hi");
        check(op_ici_attr_set_ptr(ici, "p", &target).has_value() && *op_ici_attr_get_ptr(ici, "p") == &target);
        check(*op_ici_attr_exists(ici, "v") && !*op_ici_attr_exists(ici, "q"));
        check(op_ici_attr_get_str(ici, "n").error() == KpError::TypeMismatch);
        check(op_ici_attr_get_dbl(ici, "q").error() == KpError::NotFound);
        check(op_ici_create("nope").error() == KpError::InvalidFormat);
        check(op_ici_print(ici).has_value());
        packet::Ici bare;
        check(op_ici_attr_set_dbl(bare, "v", 1.0).error() == KpError::InvalidFormat);
        check(!*op_ici_attr_exists(bare, "v"));
        check(op_ici_destroy(ici).has_value());
    };
#undef check
    REQUIRE(net.run_until(sec(1)));
    INFO("failed check lines: " << [&] { std::string t; for (int l : failed) t += std::to_string(l) + " "; return t; }());
    CHECK(failed.empty());
}

TEST_CASE("subqueue KPs on a queue module, priority insertion by packet priority, op_q_*") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    ModuleAttrs ma;
    ma.process_model = "a";
    ma.subqueues = 2;
    ma.pk_capacity = 3;
    const ObjId n = *net.add_node("n");
    const ObjId qm = *net.add_module(n, "q", ModuleKind::Queue, ma);
    std::vector<int> failed;
    auto check = [&](bool c, int line) {
        if (!c) failed.push_back(line);
    };
#define check(c) check((c), __LINE__)
    a->on_init = [&](Process&) {
        auto p1 = *op_pk_create(10), p2 = *op_pk_create(20), p3 = *op_pk_create(30), p4 = *op_pk_create(40);
        const auto i1 = p1.id(), i2 = p2.id(), i3 = p3.id();
        (void)op_pk_priority_set(p1, 1);
        (void)op_pk_priority_set(p2, 5);
        (void)op_pk_priority_set(p3, 5);
        check(*op_subq_pk_insert(0, std::move(p1), OPC_QPOS_PRIO) == OPC_QINS_OK);
        check(*op_subq_pk_insert(0, std::move(p2), OPC_QPOS_PRIO) == OPC_QINS_OK);
        check(*op_subq_pk_insert(0, std::move(p3), OPC_QPOS_PRIO) == OPC_QINS_OK);  // p2 p3 p1
        check(*op_subq_pk_insert(0, std::move(p4), OPC_QPOS_TAIL) == OPC_QINS_FAIL);  // capacity 3
        check(*op_subq_stat(0, OPC_QSTAT_OVERFLOWS) == 1.0);
        check((*op_subq_pk_access(0, OPC_QPOS_HEAD))->id() == i2);
        check((*op_subq_pk_access(0, 1))->id() == i3);
        check((*op_subq_pk_access(0, OPC_QPOS_TAIL))->id() == i1);
        check(*op_subq_stat(0, OPC_QSTAT_PKSIZE) == 3.0 && *op_subq_stat(0, OPC_QSTAT_BITSIZE) == 60.0);
        check(!*op_subq_empty(0) && *op_subq_empty(1) && !*op_q_empty());
        check(op_subq_empty(2).error() == KpError::InvalidSubqueue);
        check(op_subq_pk_remove(1, OPC_QPOS_HEAD).error() == KpError::EmptyStream);
        check(*op_subq_stat(1, OPC_QSTAT_UNDERFLOWS) == 1.0);
        check(*op_q_stat(OPC_QSTAT_PKSIZE) == 3.0 && *op_q_stat(OPC_QSTAT_UNDERFLOWS) == 1.0);
        check(*op_q_stat(OPC_QSTAT_PKSIZE_MAX) == 3.0);
        auto r = *op_subq_pk_remove(0, OPC_QPOS_HEAD);
        check(r.id() == i2);
        (void)op_pk_destroy(r);
        check(op_subq_flush(0).has_value() && *op_subq_empty(0) && *op_q_empty());
        check(op_q_flush().has_value());
        check(*op_q_stat(OPC_QSTAT_PKSIZE) == 0.0);
        check(op_subq_priority_set().error() == KpError::Unimplemented);
    };
#undef check
    REQUIRE(net.run_until(sec(1)));
    INFO("failed check lines: " << [&] { std::string t; for (int l : failed) t += std::to_string(l) + " "; return t; }());
    CHECK(failed.empty());
    CHECK(net.module(qm)->subqueues().size() == 2);
    CHECK(net.object_count() > qm + 2);  // two subqueue objects were created
}

TEST_CASE("U4 a dimensioned global statistic is one series per index, and each is reachable") {
    // The reference registers a global with a dimension index exactly as it registers a local one
    // -- oms_dim_stat_support.ex.c:366 is `op_stat_reg (name, next_dim_index, stat_type)` in the
    // `else` arm whose `if` is the LOCAL case with the same index. We stored `dim_index` on every
    // record and ignored it on lookup, so a model registering one name across several indices got
    // one interleaved mixture and no way to ask for a single index. OSPF writes four names across
    // sixteen areas (ospf/src/stats.cpp:87-93), so sixty-four series were kept and unreachable.
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    const ObjId m1 = add_proc(net, "n1", "a", "a");
    const ObjId m2 = add_proc(net, "n2", "a", "a");
    REQUIRE(m1 != m2);  // two distinct modules, so each series below really is a cross-module merge
    a->on_init = [&](Process& p) {
        // Two indices of one name, plus the undimensioned series of the SAME name, which is the
        // case that forces `kAnyStatIndex` to differ from `kStatIndexNone`.
        auto g0 = *op_stat_reg("G.Area", 0, OPC_STAT_GLOBAL);
        auto g1 = *op_stat_reg("G.Area", 1, OPC_STAT_GLOBAL);
        auto gn = *op_stat_reg("G.Area", OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
        REQUIRE(op_stat_valid(g0));
        REQUIRE(op_stat_valid(g1));
        // Registration is per (name, index), so asking again for index 0 is the same handle and
        // index 1 is a different one.
        REQUIRE(*op_stat_reg("G.Area", 0, OPC_STAT_GLOBAL) == g0);
        REQUIRE_FALSE(g0 == g1);
        REQUIRE_FALSE(g0 == gn);
        const double who = p.module().objid() == m1 ? 1.0 : 2.0;
        REQUIRE(op_stat_write(g0, who));
        REQUIRE(op_stat_write(g1, who + 10.0));
        REQUIRE(op_stat_write(gn, who + 100.0));
    };
    REQUIRE(net.run_until(sec(1)));
    REQUIRE(net.errors().empty());

    // Unchanged: a bare lookup still merges every index, which is what every caller before this
    // meant and what the determinism digests hash. Six samples, two modules times three series,
    // ordered by (time, module objid, write order).
    CHECK(net.global_stat("G.Area") ==
          std::vector<Sample>{{SimTime{}, 1.0},  {SimTime{}, 11.0},  {SimTime{}, 101.0},
                              {SimTime{}, 2.0},  {SimTime{}, 12.0},  {SimTime{}, 102.0}});

    // New: each index is its own series, and each still merges across the two modules.
    CHECK(net.global_stat("G.Area", 0) ==
          std::vector<Sample>{{SimTime{}, 1.0}, {SimTime{}, 2.0}});
    CHECK(net.global_stat("G.Area", 1) ==
          std::vector<Sample>{{SimTime{}, 11.0}, {SimTime{}, 12.0}});
    // And the undimensioned series of the same name is reachable without picking up the other two.
    CHECK(net.global_stat("G.Area", kStatIndexNone) ==
          std::vector<Sample>{{SimTime{}, 101.0}, {SimTime{}, 102.0}});
    // An index nobody registered is empty rather than a merge.
    CHECK(net.global_stat("G.Area", 7).empty());

    // The name list is unchanged -- one name. The key list is what a harness walking every SERIES
    // needs, and the two now say different things on purpose.
    CHECK(net.global_stat_names() == std::vector<std::string>{"G.Area"});
    CHECK(net.global_stat_keys() ==
          std::vector<std::pair<std::string, int>>{{"G.Area", kStatIndexNone},
                                                   {"G.Area", 0},
                                                   {"G.Area", 1}});

    // And the written results carry one vector per series, with the same `" [i]"` suffix a
    // dimensioned LOCAL statistic already got ("G.Dim [3]" in the case below). This is the half of
    // U4 that was real data loss rather than an awkward API: a reduction per area could not be
    // recovered from a run directory at all, because the samples arrived interleaved in one vector
    // with nothing marking which area each came from.
    const auto dir = std::filesystem::temp_directory_path() / ("netlab_u4_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    auto w = results::RunWriter::create(dir, results::RunMeta{.run_id = 1, .seed = 1});
    REQUIRE(w);
    REQUIRE(net.write_results(*w));
    REQUIRE(w->close());
    auto run = results::RunReader::open(dir);
    REQUIRE(run);
    auto v0 = run->open_vector(std::string(Network::kGlobalOwner), "G.Area [0]");
    auto v1 = run->open_vector(std::string(Network::kGlobalOwner), "G.Area [1]");
    auto vn = run->open_vector(std::string(Network::kGlobalOwner), "G.Area");
    REQUIRE(v0);
    REQUIRE(v1);
    REQUIRE(vn);
    // Two rows each, one per module, and no opening row -- a global statistic is attached to no
    // object, so there is nothing whose value at the run's start a row could carry.
    CHECK(v0->size() == 2);
    CHECK(v1->size() == 2);
    CHECK(vn->size() == 2);
    CHECK(v0->at(0).second == 1.0);
    CHECK(v1->at(0).second == 11.0);
    CHECK(vn->at(0).second == 101.0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("statistics: local/global merge, scalars, annotation, results written to a run directory") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a");
    const ObjId m1 = add_proc(net, "n1", "a", "a");
    const ObjId m2 = add_proc(net, "n2", "a", "a");
    a->on_init = [&](Process& p) {
        auto l = *op_stat_reg("G.Local", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        auto g = *op_stat_reg("G.Shared", OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
        auto d = *op_stat_reg("G.Dim", 3, OPC_STAT_LOCAL);
        REQUIRE(*op_stat_reg("G.Local", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL) == l);  // idempotent
        REQUIRE(op_stat_valid(l));
        REQUIRE(op_stat_annotate(l, "note"));
        const double who = p.module().objid() == m1 ? 1.0 : 2.0;
        REQUIRE(op_stat_write(l, who));
        REQUIRE(op_stat_write_t(g, who, sec(0.5)));
        REQUIRE(op_stat_write(g, who * 10));
        REQUIRE(op_stat_write(d, 3.0));
        REQUIRE(op_stat_scalar_write("Final", who));
        REQUIRE(!op_stat_write(Stathandle{}, 1.0));
        REQUIRE(!op_stat_reg("", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL));
    };
    REQUIRE(net.run_until(sec(1)));
    REQUIRE(net.errors().empty());
    REQUIRE(net.local_stat(m1, "G.Local"));
    CHECK(*net.local_stat(m1, "G.Local") == std::vector<Sample>{{SimTime{}, 1.0}});
    CHECK(*net.local_stat(m2, "G.Local") == std::vector<Sample>{{SimTime{}, 2.0}});
    CHECK(net.local_stat(m2, "G.Dim", 3)->size() == 1);
    CHECK(net.local_stat(m2, "G.Dim") == nullptr);
    CHECK(net.module(m1)->find_stat("G.Local")->annotation == "note");
    // merged by (time, module objid, order): t=0 writes first (m1 then m2), then the t=0.5 ones
    CHECK(net.global_stat("G.Shared") ==
          std::vector<Sample>{{SimTime{}, 10.0}, {SimTime{}, 20.0}, {sec(0.5), 1.0}, {sec(0.5), 2.0}});
    CHECK(net.global_stat_names() == std::vector<std::string>{"G.Shared"});
    REQUIRE(net.scalars().size() == 2);
    CHECK(net.scalars()[0].owner == "n1.a");
    CHECK(net.scalars()[1].value == 2.0);

    const auto dir = std::filesystem::temp_directory_path() / ("netlab_process_kp_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    auto w = results::RunWriter::create(dir, results::RunMeta{.run_id = 1, .seed = 1});
    REQUIRE(w);
    REQUIRE(net.write_results(*w));
    REQUIRE(w->close());
    auto run = results::RunReader::open(dir);
    REQUIRE(run);
    auto v = run->open_vector("n1.a", "G.Local");
    REQUIRE(v);
    // Two rows, not one: a local statistic's series opens with the row at t = 0 carrying no value,
    // which is not a sample (tests/test_series_bounds.cpp has the rule and the measurement).
    CHECK(v->size() == 2);
    CHECK(std::isnan(v->at(0).second));
    CHECK(v->at(1) == std::pair<std::int64_t, double>{0, 1.0});
    auto gv = run->open_vector(std::string(Network::kGlobalOwner), "G.Shared");
    REQUIRE(gv);
    CHECK(gv->size() == 4);  // a global statistic has no opening row
    auto dv = run->open_vector("n2.a", "G.Dim [3]");
    REQUIRE(dv);
    CHECK(dv->size() == 2);
    CHECK(run->scalars().records().size() == 2);
    CHECK(run->scalars().find("n2.a", "Final")->value == 2.0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("op_stat_rename gives a display name without changing the series key") {
    // The pattern BGP needs (sim/docs/spec-bgp.md 16.1): one registered name with several
    // indices, each index renamed to its own display name.
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    const ObjId m = add_proc(net, "n1", "a", "a");
    std::vector<int> failed;
    a->on_init = [&](Process&) {
        auto total = *op_stat_reg("BGP.Traffic Sent (packets/sec)", 0, OPC_STAT_LOCAL);
        auto updates = *op_stat_reg("BGP.Traffic Sent (packets/sec)", 1, OPC_STAT_LOCAL);
        if (!op_stat_rename(total, "Traffic Sent (packets/sec)")) failed.push_back(__LINE__);
        if (!op_stat_rename(updates, "Updates Sent (packets/sec)")) failed.push_back(__LINE__);
        if (!op_stat_write(updates, 1.0)) failed.push_back(__LINE__);
        if (!op_stat_write(updates, 0.0)) failed.push_back(__LINE__);
        // An invalid handle and an empty name are refused.
        if (op_stat_rename(Stathandle{}, "x")) failed.push_back(__LINE__);
        if (op_stat_rename(total, "")) failed.push_back(__LINE__);
    };
    REQUIRE(net.run_until(sec(1)));
    INFO("failed check lines: " << [&] { std::string t; for (int l : failed) t += std::to_string(l) + " "; return t; }());
    CHECK(failed.empty());
    const ProcessorModule* mod = net.module(m);
    REQUIRE(mod != nullptr);
    const auto* t0 = mod->find_stat("BGP.Traffic Sent (packets/sec)", 0);
    const auto* t1 = mod->find_stat("BGP.Traffic Sent (packets/sec)", 1);
    REQUIRE(t0 != nullptr);
    REQUIRE(t1 != nullptr);
    CHECK(t0->display_name == "Traffic Sent (packets/sec)");
    CHECK(t0->shown_name() == "Traffic Sent (packets/sec)");
    CHECK(t1->shown_name() == "Updates Sent (packets/sec)");
    // The registration name is still the key, so the already-written series is not orphaned.
    CHECK(t1->name == "BGP.Traffic Sent (packets/sec)");
    REQUIRE(net.local_stat(m, "BGP.Traffic Sent (packets/sec)", 1));
    CHECK(net.local_stat(m, "BGP.Traffic Sent (packets/sec)", 1)->size() == 2);
    // A statistic that was never renamed shows its registration name.
    const auto* plain = mod->find_stat("BGP.Traffic Sent (packets/sec)", 0);
    CHECK(plain->name == "BGP.Traffic Sent (packets/sec)");
}

TEST_CASE("typed indexed-field KPs, queue timestamps, stream indices and the new scalars") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    auto b = add_scripted(net, "b");
    packet::FormatDef fd;
    fd.name = "typed";
    fd.fields = {packet::FieldDef::uint_("u", 64), packet::FieldDef::int_("i", 32),
                 packet::FieldDef::real("d"), packet::FieldDef::packet("inner"),
                 packet::FieldDef::uint_("narrow", 8)};
    REQUIRE(net.formats().add(fd));
    const ObjId am = add_proc(net, "n", "a", "a", 0, ModuleKind::Queue);
    const ObjId bm = add_proc(net, "n", "b", "b");
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 3}));
    REQUIRE(net.add_stream(bm, am, StreamAttrs{.src_index = 2, .dest_index = 1}));
    bool ok = true;
    int nth = 0, first_bad = -1;
    auto check = [&](bool c) {
        ++nth;
        if (!c && first_bad < 0) first_bad = nth;
        ok = ok && c;
    };
    int cleared = -1;
    std::uint64_t ev_seen = 1234;
    a->on_init = [&](Process&) {
        auto pk = op_pk_create_fmt("typed");
        REQUIRE(pk);
        check(*op_pk_name_to_index("typed", "d") == 2 && !op_pk_name_to_index("typed", "nope").has_value());
        check(!op_pk_name_to_index("nosuch", "d").has_value());
        check(op_pk_fd_set_int32(*pk, 0, 7).has_value() && *op_pk_fd_get_int32(*pk, 0) == 7);
        check(op_pk_fd_set_int64(*pk, 1, -9).has_value() && *op_pk_fd_get_int64(*pk, 1) == -9);
        check(op_pk_fd_set_dbl(*pk, 2, 1.5).has_value() && *op_pk_fd_get_dbl(*pk, 2) == 1.5);
        check(op_pk_fd_set_objid(*pk, 0, 12).has_value() && *op_pk_fd_get_objid(*pk, 0) == 12);
        check(op_pk_fd_set_pkid(*pk, 0, 34).has_value() && *op_pk_fd_get_pkid(*pk, 0) == 34);
        int local = 5;
        check(op_pk_fd_set_ptr(*pk, 0, &local).has_value() && *op_pk_fd_get_ptr(*pk, 0) == &local);
        check(*op_pk_fd_access_ptr(*pk, 0) == &local && *op_pk_fd_access_read_only_ptr(*pk, 0) == &local);
        check(op_pk_fd_set_info(*pk, 0, nullptr).has_value());
        check(op_pk_fd_set_ptr(*pk, 2, &local).error() == KpError::TypeMismatch);
        check(!op_pk_fd_set_ptr(*pk, 4, &local).has_value());  // an 8-bit field cannot hold it
        check(op_pk_fd_set_int32(*pk, 9, 1).error() == KpError::NotFound);
        // nested packet through the typed field family
        auto inner = op_pk_create(80);
        REQUIRE(inner);
        const packet::PacketId inner_id = inner->id();
        check(op_pk_fd_set_pkt(*pk, 3, std::move(*inner)).has_value());
        auto got = op_pk_fd_get_pkt(*pk, 3);
        check(got && got->id() == inner_id && !op_pk_fd_get_pkt(*pk, 3).has_value());
        (void)op_pk_destroy(*got);

        // queue timestamps live with the packet
        check(!op_q_insert_time(*pk).has_value());
        check(*op_subq_pk_insert(0, *op_pk_copy(*pk), OPC_QPOS_TAIL) == OPC_QINS_OK);
        auto head = op_subq_pk_access(0, OPC_QPOS_HEAD);
        REQUIRE(head);
        check(*op_q_insert_time(**head) == SimTime{} && *op_q_wait_time(**head) == SimTime{});
        (void)op_subq_flush(0);

        check(*op_strm_max_index_in() == 1 && *op_strm_max_index_out() == 0);
        ev_seen = op_ev_count();
        auto h = op_stat_reg("G.S", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        REQUIRE(h);
        check(*op_stat_read(*h) == OPC_DBL_INVALID);
        check(op_stat_write(*h, 4.0).has_value() && *op_stat_read(*h) == 4.0);
        void* mem = op_prg_mem_alloc(8);
        mem = op_prg_mem_realloc(mem, 64);
        check(mem != nullptr);
        check(op_prg_mem_realloc(mem, 0) == nullptr);
        check(op_ima_obj_attr_get_color().error() == KpError::Unimplemented);
        check(op_prg_mt_mutex_lock().error() == KpError::Unimplemented);
        check(op_pk_bcast_unique().error() == KpError::Unimplemented);
        net.set_sim_attr("duration", AttrValue{std::string("2.5")});
        check(*op_ima_sim_attr_get_dbl("duration") == 2.5 && !op_ima_sim_attr_get_dbl("x").has_value());
        (void)op_pk_destroy(*pk);

        // three self interrupts, then clear them all again
        for (int i = 1; i <= 3; ++i) REQUIRE(op_intrpt_schedule_self(sec(i), i));
        cleared = static_cast<int>(*op_intrpt_clear_self());
    };
    REQUIRE(net.run_until(sec(4)));
    INFO("first failing check: " << first_bad);
    CHECK(ok);
    CHECK(cleared == 3);
    CHECK(ev_seen <= net.sim().events_executed());  // op_ev_count reports the kernel's counter
    CHECK(net.sim().events_executed() > 0);
    CHECK(net.module(am)->interrupts_handled() == 1);  // begsim only: the self interrupts were cleared
}

TEST_CASE("attribute defaults and symbolic values come from the process model") {
    Network net({.seed = 1});
    models::register_std_models(net.models());
    ModuleAttrs sa;
    sa.process_model = "simple_source";
    const ObjId n = *net.add_node("n", 0);
    const ObjId src = *net.add_module(n, "gen", ModuleKind::Processor, sa);
    // the model's defaults are published, with the real values and units
    CHECK(*net.attr(src, "Packet Interarrival Time") == AttrValue{std::string("constant (1.0)")});
    CHECK(*net.attr(src, "Packet Size") == AttrValue{std::string("constant (1024)")});
    CHECK(*net.attr(src, "Start Time") == AttrValue{10.0});
    CHECK(*net.attr(src, "Stop Time") == AttrValue{std::string("Infinity")});
    // "Infinity" is this attribute's symbol for -1.0, which is what a model compares against
    CHECK(net.attr_symbol(src, "Stop Time", "Infinity") == -1.0);
    CHECK(net.attr_symbol(src, "Start Time", "Infinity") == -1.0);
    CHECK(!net.attr_symbol(src, "Packet Size", "Infinity").has_value());
    CHECK(!net.attr_symbol(src, "Stop Time", "Nope").has_value());

    double stop = 0, start = 0;
    bool thousands = false;
    auto probe = add_scripted(net, "probe");
    const ObjId pm = add_proc(net, "n", "probe", "probe");
    net.set_attr(pm, "rate", AttrValue{std::string("9,600")});
    probe->on_init = [&](Process&) {
        REQUIRE(op_ima_obj_attr_get(src, "Stop Time", stop));
        REQUIRE(op_ima_obj_attr_get(src, "Start Time", start));
        double rate = 0;
        thousands = op_ima_obj_attr_get(pm, "rate", rate).has_value() && rate == 9600.0;
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(stop == -1.0);
    CHECK(start == 10.0);
    CHECK(thousands);  // OPNET stores "9,600" next to the number; the separator still parses
}

TEST_CASE("simple_source statistics, interarrival default and size rounding") {
    Network net({.seed = 4});
    models::register_std_models(net.models());
    ModuleAttrs sa;
    sa.process_model = "simple_source";
    const ObjId n = *net.add_node("n", 0);
    const ObjId src = *net.add_module(n, "gen", ModuleKind::Processor, sa);
    std::vector<Event> log;
    auto consumer = add_scripted(net, "consumer", &log);
    const ObjId dst = add_proc(net, "n", "consumer", "consumer");
    (void)consumer;
    REQUIRE(net.add_stream(src, dst, StreamAttrs{.src_index = 0, .dest_index = 0}));
    net.set_attr(src, "Start Time", AttrValue{0.0});
    net.set_attr(src, "Packet Size", AttrValue{std::string("uniform (100.5, 100.5)")});
    REQUIRE(net.run_until(sec(4.5)));
    REQUIRE(net.errors().empty());
    // default interarrival is constant (1.0): packets at 0, 1, 2, 3, 4 s
    std::vector<double> times;
    for (const Event& e : log) times.push_back(e.time.seconds());
    CHECK(times == std::vector<double>{0, 1, 2, 3, 4});
    for (const Event& e : log) CHECK(e.pk_bits == 101);  // ceil(100.5), not llround

    const auto* bits = net.local_stat(src, "Generator.Traffic Sent (bits/sec)");
    const auto* pkts = net.local_stat(src, "Generator.Traffic Sent (packets/sec)");
    const auto* size = net.local_stat(src, "Generator.Packet Size (bits)");
    const auto* gap = net.local_stat(src, "Generator.Packet Interarrival Time (secs)");
    REQUIRE((bits && pkts && size && gap));
    CHECK(bits->size() == 10);  // value then 0.0 per packet
    CHECK(pkts->size() == 10);
    CHECK(size->size() == 5);
    CHECK((*size)[0].value == 101.0);
    CHECK(gap->size() == 5);
    CHECK((*gap)[0].value == 1.0);
    // and none of bursty_source's statistic names
    CHECK(net.local_stat(src, "Traffic Source.Traffic Sent (packets)") == nullptr);
    CHECK(net.global_stat_names().empty());
}
