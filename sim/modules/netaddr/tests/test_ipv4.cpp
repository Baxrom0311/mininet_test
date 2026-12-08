#include <catch2/catch_test_macros.hpp>
#include <format>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/prefix.hpp"

using namespace netlab::netaddr;

TEST_CASE("ipv4: parse and format") {
    CHECK(Ipv4Address::parse("192.0.2.1") == Ipv4Address{192, 0, 2, 1});
    CHECK(Ipv4Address::parse("0.0.0.0") == Ipv4Address{});
    CHECK(Ipv4Address::parse("255.255.255.255") == Ipv4Address::limited_broadcast());
    CHECK(Ipv4Address{10, 1, 2, 3}.to_string() == "10.1.2.3");
    CHECK(std::format("{}", Ipv4Address{10, 1, 2, 3}) == "10.1.2.3");
    CHECK(std::format("{:>12}", Ipv4Address{10, 1, 2, 3}) == "    10.1.2.3");
    CHECK(Ipv4Address{192, 0, 2, 1}.to_uint32() == 0xc0000201u);
    CHECK(Ipv4Address{0xc0000201u}.octets() == std::array<std::uint8_t, 4>{192, 0, 2, 1});
}

TEST_CASE("ipv4: strict rejections") {
    auto e = [](std::string_view s) { return Ipv4Address::parse(s).error(); };
    CHECK(e("").code == ParseErrc::empty);
    CHECK(e("1.2.3") == ParseError{ParseErrc::too_short, 5});
    CHECK(e("1.2.3.4.5") == ParseError{ParseErrc::invalid_character, 7});
    CHECK(e("256.1.1.1") == ParseError{ParseErrc::out_of_range, 0});
    CHECK(e("1.2.3.256") == ParseError{ParseErrc::out_of_range, 6});
    CHECK(e("01.2.3.4") == ParseError{ParseErrc::invalid_character, 1});  // leading zero
    CHECK(e("1..2.3") == ParseError{ParseErrc::invalid_character, 2});
    CHECK(e("1.2.3.4 ") == ParseError{ParseErrc::invalid_character, 7});
    CHECK(e(" 1.2.3.4") == ParseError{ParseErrc::invalid_character, 0});
    CHECK(e("-1.2.3.4").code == ParseErrc::invalid_character);
    CHECK(e("1.2.3.-4").code == ParseErrc::invalid_character);
    CHECK(e("0x1.2.3.4").code == ParseErrc::invalid_character);
    CHECK(e("1.2.3.4/24").code == ParseErrc::invalid_character);
    CHECK(e("999999999999.1.1.1").code == ParseErrc::out_of_range);
}

TEST_CASE("ipv4: classification") {
    static_assert(Ipv4Address{10, 0, 0, 1}.is_private());
    static_assert(Ipv4Address{172, 16, 0, 1}.is_private());
    static_assert(Ipv4Address{172, 31, 255, 255}.is_private());
    static_assert(!Ipv4Address{172, 32, 0, 1}.is_private());
    static_assert(Ipv4Address{192, 168, 1, 1}.is_private());
    static_assert(!Ipv4Address{192, 169, 1, 1}.is_private());
    static_assert(Ipv4Address{127, 0, 0, 1}.is_loopback());
    static_assert(Ipv4Address{224, 0, 0, 5}.is_multicast());
    static_assert(Ipv4Address{224, 0, 0, 5}.is_local_network_control_multicast());
    static_assert(!Ipv4Address{224, 0, 1, 5}.is_local_network_control_multicast());
    static_assert(Ipv4Address{239, 255, 255, 255}.is_multicast());
    static_assert(!Ipv4Address{240, 0, 0, 1}.is_multicast());
    static_assert(Ipv4Address{240, 0, 0, 1}.is_reserved());
    static_assert(!Ipv4Address::limited_broadcast().is_reserved());
    static_assert(Ipv4Address{169, 254, 1, 1}.is_link_local());
    static_assert(Ipv4Address{}.is_unspecified());
    static_assert(Ipv4Address{10, 0, 0, 1}.address_class() == Ipv4Address::Class::A);
    static_assert(Ipv4Address{128, 0, 0, 1}.address_class() == Ipv4Address::Class::B);
    static_assert(Ipv4Address{192, 0, 2, 1}.address_class() == Ipv4Address::Class::C);
    static_assert(Ipv4Address{224, 0, 0, 1}.address_class() == Ipv4Address::Class::D);
    static_assert(Ipv4Address{240, 0, 0, 1}.address_class() == Ipv4Address::Class::E);
    static_assert(Ipv4Address{10, 0, 0, 1}.classful_mask_length() == 8u);
    static_assert(Ipv4Address{172, 16, 0, 1}.classful_mask_length() == 16u);
    static_assert(Ipv4Address{192, 168, 0, 1}.classful_mask_length() == 24u);
    static_assert(!Ipv4Address{224, 0, 0, 1}.classful_mask_length());
}

TEST_CASE("ipv4: bit helpers") {
    static_assert(Ipv4Address::mask_bits(0) == 0);
    static_assert(Ipv4Address::mask_bits(8) == 0xff000000u);
    static_assert(Ipv4Address::mask_bits(32) == 0xffffffffu);
    static_assert(Ipv4Address{255, 255, 254, 0}.mask_length() == 23u);
    static_assert(!Ipv4Address{255, 0, 255, 0}.mask_length());
    static_assert(Ipv4Address{}.mask_length() == 0u);
    static_assert(Ipv4Address::common_prefix_length(Ipv4Address{10, 0, 0, 0}, Ipv4Address{10, 0, 0, 0}) == 32);
    static_assert(Ipv4Address::common_prefix_length(Ipv4Address{10, 0, 0, 0}, Ipv4Address{10, 128, 0, 0}) == 8);
    static_assert(Ipv4Address::common_prefix_length(Ipv4Address{0, 0, 0, 0}, Ipv4Address{128, 0, 0, 0}) == 0);
    static_assert(Ipv4Address{128, 0, 0, 1}.bit(0));
    static_assert(Ipv4Address{128, 0, 0, 1}.bit(31));
    static_assert(!Ipv4Address{128, 0, 0, 1}.bit(1));
    static_assert(Ipv4Address{10, 1, 2, 3}.masked(16) == Ipv4Address{10, 1, 0, 0});
    static_assert(Ipv4Address{10, 1, 2, 3}.matches(Ipv4Address{10, 1, 0, 0}, 16));
    static_assert(!Ipv4Address{10, 2, 2, 3}.matches(Ipv4Address{10, 1, 0, 0}, 16));
    static_assert(Ipv4Address::limited_broadcast().next() == Ipv4Address{});
    static_assert(Ipv4Address{}.prev() == Ipv4Address::limited_broadcast());
}

TEST_CASE("ipv4 prefix: construction and parse") {
    Ipv4Prefix p{Ipv4Address{10, 1, 2, 3}, 16};  // normalising
    CHECK(p.network() == Ipv4Address{10, 1, 0, 0});
    CHECK(p.length() == 16);
    CHECK(p.to_string() == "10.1.0.0/16");
    CHECK(std::format("{}", p) == "10.1.0.0/16");
    CHECK(Ipv4Prefix{Ipv4Address{1, 2, 3, 4}, 99}.length() == 32);  // clamped
    CHECK(Ipv4Prefix::make(Ipv4Address{10, 1, 2, 3}, 16) == std::nullopt);
    CHECK(Ipv4Prefix::make(Ipv4Address{10, 1, 0, 0}, 16) == p);
    CHECK(Ipv4Prefix::make(Ipv4Address{10, 1, 0, 0}, 33) == std::nullopt);

    CHECK(Ipv4Prefix::parse("10.1.0.0/16") == p);
    CHECK(Ipv4Prefix::parse("10.1.0.0/255.255.0.0") == p);
    CHECK(Ipv4Prefix::parse("0.0.0.0/0") == Ipv4Prefix::default_route());
    CHECK(Ipv4Prefix::parse("10.1.2.3/32") == Ipv4Prefix::host(Ipv4Address{10, 1, 2, 3}));
    auto e = [](std::string_view s) { return Ipv4Prefix::parse(s).error(); };
    CHECK(e("").code == ParseErrc::empty);
    CHECK(e("10.1.0.0") == ParseError{ParseErrc::bad_prefix_length, 8});
    CHECK(e("10.1.0.0/") == ParseError{ParseErrc::bad_prefix_length, 9});
    CHECK(e("10.1.0.0/33") == ParseError{ParseErrc::bad_prefix_length, 9});
    CHECK(e("10.1.0.0/016") == ParseError{ParseErrc::bad_prefix_length, 10});
    CHECK(e("10.1.0.0/1x") == ParseError{ParseErrc::bad_prefix_length, 10});
    CHECK(e("10.1.2.3/16") == ParseError{ParseErrc::host_bits_set, 0});
    CHECK(e("10.1.0.0/255.0.255.0") == ParseError{ParseErrc::non_contiguous_mask, 9});
    CHECK(e("10.1.0.0/255.255.0.256") == ParseError{ParseErrc::out_of_range, 19});
    CHECK(e("10.1.0.x/16").code == ParseErrc::invalid_character);
}

TEST_CASE("ipv4 prefix: set operations") {
    Ipv4Prefix p = *Ipv4Prefix::parse("10.1.0.0/16");
    CHECK(p.mask() == Ipv4Address{255, 255, 0, 0});
    CHECK(p.hostmask() == Ipv4Address{0, 0, 255, 255});
    CHECK(p.last_address() == Ipv4Address{10, 1, 255, 255});
    CHECK(p.contains(Ipv4Address{10, 1, 200, 7}));
    CHECK(!p.contains(Ipv4Address{10, 2, 0, 0}));
    CHECK(p.contains(*Ipv4Prefix::parse("10.1.4.0/24")));
    CHECK(p.contains(p));
    CHECK(!p.contains(*Ipv4Prefix::parse("10.0.0.0/8")));
    CHECK(Ipv4Prefix::default_route().contains(Ipv4Address{1, 2, 3, 4}));
    CHECK(Ipv4Prefix::default_route().is_default());
    CHECK(Ipv4Prefix::host(Ipv4Address{1, 2, 3, 4}).is_host());
    CHECK(p.parent() == Ipv4Prefix::parse("10.0.0.0/15"));
    CHECK(Ipv4Prefix::default_route().parent() == std::nullopt);
    CHECK(p.child(false) == Ipv4Prefix::parse("10.1.0.0/17"));
    CHECK(p.child(true) == Ipv4Prefix::parse("10.1.128.0/17"));
    CHECK(Ipv4Prefix::host(Ipv4Address{1, 2, 3, 4}).child(true) == std::nullopt);
    // aggregation
    auto a = *Ipv4Prefix::parse("10.1.0.0/17"), b = *Ipv4Prefix::parse("10.1.128.0/17");
    CHECK(Ipv4Prefix::aggregate(a, b) == p);
    CHECK(Ipv4Prefix::aggregate(b, a) == p);
    CHECK(Ipv4Prefix::aggregate(a, a) == std::nullopt);
    CHECK(Ipv4Prefix::aggregate(a, *Ipv4Prefix::parse("10.2.0.0/17")) == std::nullopt);  // not siblings
    CHECK(Ipv4Prefix::aggregate(a, *Ipv4Prefix::parse("10.1.128.0/18")) == std::nullopt);  // different lengths
    CHECK(Ipv4Prefix::aggregate(Ipv4Prefix::default_route(), Ipv4Prefix::default_route()) == std::nullopt);
    // common supernet
    CHECK(Ipv4Prefix::common(*Ipv4Prefix::parse("10.1.0.0/24"), *Ipv4Prefix::parse("10.1.255.0/24")) == p);
    CHECK(Ipv4Prefix::common(p, *Ipv4Prefix::parse("10.1.4.0/24")) == p);
    CHECK(Ipv4Prefix::common(*Ipv4Prefix::parse("0.0.0.0/8"), *Ipv4Prefix::parse("128.0.0.0/8")) == Ipv4Prefix::default_route());
    // longest-prefix comparison
    CHECK(a.more_specific_than(p));
    CHECK(!p.more_specific_than(a));
    MoreSpecificFirst<Ipv4Address> cmp;
    CHECK(cmp(a, p));
    CHECK(!cmp(p, a));
    CHECK(cmp(a, b));  // same length: by network
}
