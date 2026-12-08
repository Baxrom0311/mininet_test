// nlmpack <in.json> -o <out.nlm> : validates the JSON model and writes canonical .nlm.
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "json_codec.hpp"

int main(int argc, char** argv) {
    std::string in, out;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "-h" || a == "--help") { std::cout << "usage: nlmpack <in.json> -o <out.nlm>\n"; return 0; }
        else if (in.empty()) in = a;
        else { std::cerr << "nlmpack: unexpected argument '" << a << "'\n"; return 2; }
    }
    if (in.empty() || out.empty()) { std::cerr << "usage: nlmpack <in.json> -o <out.nlm>\n"; return 2; }
    std::ifstream f(in, std::ios::binary);
    if (!f) { std::cerr << "nlmpack: cannot read " << in << "\n"; return 1; }
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto m = netlab::model::json::from_json(text);
    if (!m) { std::cerr << "nlmpack: " << in << ": " << m.error().to_string() << "\n"; return 1; }
    if (auto w = netlab::model::write_file(*m, out); !w) {
        std::cerr << "nlmpack: " << w.error().to_string() << "\n";
        return 1;
    }
    return 0;
}
