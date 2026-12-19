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
#include <cctype>
#include <filesystem>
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
    bool in_ours = false;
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
            in_ours = false;
            continue;
        }
        if (cur == nullptr) continue;
        if (auto v = field_after(line, "Module"); !v.empty()) cur->module = v;
        if (auto v = field_after(line, "Status"); !v.empty()) cur->status = v;
        if (auto v = field_after(line, "Reference"); !v.empty()) cur->reference = v;
        if (auto v = field_after(line, "Ours"); !v.empty()) {
            cur->ours = v;
            in_ours = true;
            continue;
        }
        // A field wraps onto indented continuation lines, and `Ours` often carries its later
        // citations there. Reading only the first line is how a stale citation hides.
        if (in_ours) {
            if (line.rfind("  ", 0) == 0 && line.rfind("- ", 0) != 0) {
                cur->ours += " " + line.substr(2);
                continue;
            }
            in_ours = false;
        }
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

// Every `sim/...` path the `Ours` field cites, with the line number if it gave one. The register's
// convention -- 186 of its 238 path citations already written out in full -- is a repo-root-relative
// path; the rest are relative to the module of the most recent full path in the same field, so that
// is carried forward here. A bare `:NNN` continues the previous path.
std::vector<std::pair<std::string, int>> our_citations(const std::string& ours) {
    std::vector<std::pair<std::string, int>> out;
    std::string carry_dir;   // "sim/modules/<module>/" of the last explicit path
    std::string carry_file;  // the last path, for a bare ":NNN"
    std::size_t i = 0;
    while ((i = ours.find('`', i)) != std::string::npos) {
        const std::size_t end = ours.find('`', i + 1);
        if (end == std::string::npos) break;
        const std::string span = ours.substr(i + 1, end - i - 1);
        i = end + 1;
        std::size_t p = 0;
        while (p < span.size()) {
            const std::size_t semi = span.find(';', p);
            std::string part = span.substr(p, semi == std::string::npos ? std::string::npos : semi - p);
            p = semi == std::string::npos ? span.size() : semi + 1;
            while (!part.empty() && part.front() == ' ') part.erase(part.begin());
            while (!part.empty() && (part.back() == ' ' || part.back() == ',')) part.pop_back();
            if (part.empty()) continue;

            std::string file;
            std::string rest;
            if (part.front() == ':') {
                if (carry_file.empty()) continue;  // ":NNN" with nothing to continue
                file = carry_file;
                rest = part.substr(1);
            } else {
                const std::size_t colon = part.find(':');
                file = part.substr(0, colon);
                rest = colon == std::string::npos ? "" : part.substr(colon + 1);
                // Only a source path is a citation; prose in the same field is not.
                bool is_src = false;
                for (const char* ext : {".cpp", ".hpp", ".h", ".py", ".cmake"}) {
                    const std::size_t n = std::string(ext).size();
                    if (file.size() > n && file.compare(file.size() - n, n, ext) == 0) is_src = true;
                }
                if (!is_src) continue;
                if (file.rfind("sim/", 0) == 0) {
                    const std::size_t slash = file.find('/', file.find('/', 4) + 1);
                    carry_dir = slash == std::string::npos ? "" : file.substr(0, slash + 1);
                } else if (!carry_dir.empty()) {
                    file = carry_dir + file;
                }
                carry_file = file;
            }
            int line = 0;
            if (!rest.empty() && std::isdigit(static_cast<unsigned char>(rest.front())))
                line = std::stoi(rest);
            out.emplace_back(file, line);
        }
    }
    return out;
}

std::size_t line_count(const std::filesystem::path& p) {
    std::ifstream f(p);
    std::size_t n = 0;
    std::string l;
    while (std::getline(f, l)) ++n;
    return n;
}

}  // namespace

// The reference side of every entry is inventoried by `sim/tools/opnet/cleanroom_scan.py`. OUR side
// was checked only for containing the string "sim/", which is how it drifted: closing five findings
// on 2026-12-19 turned up a citation pointing at `trace::failure_recovery` instead of the two
// constants it named, one naming a function that had moved file, and four whose bare relative path
// could resolve into either of two modules -- `src/format.cpp` exists in both `packet` and `cli`.
//
// What this checks is deliberately the part that cannot give a false pass: the file is there, and
// it is long enough to have the line. It does NOT check that the line says what the entry claims --
// that needs a person, exactly as the header above says of the findings themselves. Every one of
// the 308 line citations is inside its file today, so a wrong-line-within-a-file citation is what
// remains uncaught; this catches the file-level drift, which is the kind that was actually found.
TEST_CASE("every path the register cites on our side exists, at the line it cites", "[findings]") {
    const Register reg = parse();
    // NETLAB_DOCS_DIR is handed down with `..` components still in it, so it has to be normalised
    // before parent_path means what it reads like.
    const std::filesystem::path root = std::filesystem::path(NETLAB_DOCS_DIR)
                                           .lexically_normal()
                                           .parent_path()
                                           .parent_path();
    REQUIRE(std::filesystem::is_directory(root / "sim"));
    std::size_t checked = 0;
    std::size_t with_line = 0;
    for (const Entry& e : reg.entries) {
        for (const auto& [file, line] : our_citations(e.ours)) {
            INFO("finding " << e.id << " cites " << file << (line > 0 ? ":" + std::to_string(line) : ""));
            // A citation must be resolvable from the repository root. A bare relative path that
            // only works if the reader guesses the module is not a citation.
            REQUIRE(file.rfind("sim/", 0) == 0);
            REQUIRE(std::filesystem::is_regular_file(root / file));
            ++checked;
            if (line > 0) {
                ++with_line;
                CHECK(line_count(root / file) >= static_cast<std::size_t>(line));
            }
        }
    }
    // A guard against the check silently passing because the parser stopped finding anything.
    CHECK(checked > 300);
    CHECK(with_line > 280);
}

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
