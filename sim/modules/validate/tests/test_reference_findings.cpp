// The reference disagreement register is machine-checked, so that it can only shrink.
//
// Why this test exists. `sim/docs/reference-findings.md` names, one by one, every place where this
// simulator and the reference are known to disagree. A register of that kind rots in three ways and
// all three happened to this project's earlier open-item lists: an entry is added without anyone
// noticing the total move, an entry is edited until it no longer says where to look, and an entry is
// quietly dropped when its claim becomes inconvenient. Six recorded open items turned out to be
// mis-stated across two waves, and two recorded "facts" -- `atm.md` F12 and `spec-ethernet-arp.md`
// section 2 -- turned out to be false, which is what started this register in the first place.
//
// So the register declares its own count, and this test holds the file to it. Adding a finding
// fails until the count is raised. Closing one fails until the count is lowered, which is the point:
// the fix, the deletion and the count move together in one change. Dropping a citation fails too,
// because an entry nobody can check is worse than no entry -- it reads as settled.
//
// What this test does NOT do: it does not check that a finding is true. It cannot. Every entry
// carries a status, and the register says plainly that anything not marked VERIFIED is one reading's
// claim. Verification is a person reading both cited sides.
#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

namespace {

struct Entry {
    std::string id;
    std::string title;
    std::string module;
    std::string status;
    std::string reference;
    std::string ours;
    bool has_differs = false;
    bool has_observable = false;
};

std::string field_after(const std::string& line, const std::string& label) {
    const std::string needle = "- **" + label + ":**";
    if (line.rfind(needle, 0) != 0) return {};
    std::string v = line.substr(needle.size());
    while (!v.empty() && v.front() == ' ') v.erase(v.begin());
    return v;
}

struct Register {
    std::vector<Entry> entries;
    int declared_open = -1;
};

Register parse() {
    const std::string path = std::string(NETLAB_DOCS_DIR) + "/reference-findings.md";
    std::ifstream in(path);
    REQUIRE(in.good());  // the register must exist and be readable

    Register reg;
    std::string line;
    Entry* cur = nullptr;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.rfind("    open findings: ", 0) == 0) {
            reg.declared_open = std::stoi(line.substr(std::string("    open findings: ").size()));
            continue;
        }
        if (line.rfind("### ", 0) == 0) {
            // "### I1 — title"
            const std::string rest = line.substr(4);
            const std::size_t sp = rest.find(' ');
            REQUIRE(sp != std::string::npos);
            reg.entries.push_back(Entry{});
            cur = &reg.entries.back();
            cur->id = rest.substr(0, sp);
            cur->title = rest.substr(sp + 1);
            if (cur->title.rfind("\xe2\x80\x94 ", 0) == 0) cur->title = cur->title.substr(4);
            continue;
        }
        if (cur == nullptr) continue;
        if (auto v = field_after(line, "Module"); !v.empty()) cur->module = v;
        if (auto v = field_after(line, "Status"); !v.empty()) cur->status = v;
        if (auto v = field_after(line, "Reference"); !v.empty()) cur->reference = v;
        if (auto v = field_after(line, "Ours"); !v.empty()) cur->ours = v;
        if (!field_after(line, "What differs").empty()) cur->has_differs = true;
        if (!field_after(line, "Observable").empty()) cur->has_observable = true;
    }
    return reg;
}

bool cites_reference_source(const std::string& s) {
    // A reference citation names a file of the reference's own tree, or a function in it. Both
    // forms are accepted, because some of the reference's functions are worth naming without a line
    // number that the next release would move.
    for (const char* ext : {".ex.c", ".pr.c", ".pr.m", ".nd.m", ".h`", ".h:"}) {
        if (s.find(ext) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("the register declares a count and the count is right", "[findings]") {
    const Register reg = parse();
    REQUIRE(reg.declared_open >= 0);
    REQUIRE_FALSE(reg.entries.empty());

    const auto open = static_cast<int>(std::count_if(
        reg.entries.begin(), reg.entries.end(),
        [](const Entry& e) { return e.status.rfind("open", 0) == 0; }));

    // Exact in both directions. A new finding fails until the declared count is raised; a closed one
    // fails until it is lowered.
    CHECK(open == reg.declared_open);
}

TEST_CASE("every finding is identified and can be checked", "[findings]") {
    const Register reg = parse();
    std::set<std::string> ids;

    for (const Entry& e : reg.entries) {
        INFO("finding " << e.id << ": " << e.title);

        // A stable identifier, one letter for the module family and a number, unique in the file.
        REQUIRE(e.id.size() >= 2);
        // One letter per module family: V cross-module (verified), O ospf, I ip, A atm, S isis,
        // B bgp, F framerelay, T tcp, M mpls, W wireless, R rip, E eigrp, G multicast, P apps,
        // N rng, U results, K process/kernel. A new family adds its letter here.
        CHECK(std::string("VOIASBFTMWREGPNUK").find(e.id[0]) != std::string::npos);
        CHECK(std::all_of(e.id.begin() + 1, e.id.end(),
                          [](unsigned char c) { return std::isdigit(c) != 0; }));
        CHECK(ids.insert(e.id).second);

        // Both sides cited, because an entry nobody can check reads as settled.
        CHECK_FALSE(e.module.empty());
        CHECK_FALSE(e.status.empty());
        CHECK(cites_reference_source(e.reference));
        CHECK(e.ours.find("sim/") != std::string::npos);

        // And it says what differs and what that does, which is what makes it actionable.
        CHECK(e.has_differs);
        CHECK(e.has_observable);
    }
}

TEST_CASE("a finding's status says whether anyone verified it", "[findings]") {
    const Register reg = parse();
    for (const Entry& e : reg.entries) {
        INFO("finding " << e.id);
        const bool open = e.status.rfind("open", 0) == 0;
        const bool closed = e.status.rfind("closed", 0) == 0;
        CHECK((open || closed));
        // How much is known is said out loud, never left to be inferred from silence. This is the
        // whole reason the register is trustworthy: the reader can tell a read claim from a checked
        // one. Three states, and the middle one earns its place -- PLAUSIBLE means the reference
        // side was read and confirmed but the conclusion rests on an inference, which is a
        // different thing from nobody having looked.
        CHECK((e.status.find("VERIFIED") != std::string::npos ||
               e.status.find("unverified") != std::string::npos ||
               e.status.find("PLAUSIBLE") != std::string::npos));
    }
}
