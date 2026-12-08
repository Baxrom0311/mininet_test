// nlmdump <file.nlm> [-o out.json] : prints a model as JSON.
#include <fstream>
#include <iostream>
#include <string>

#include "json_codec.hpp"

int main(int argc, char** argv) {
    std::string in, out;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "-h" || a == "--help") { std::cout << "usage: nlmdump <file.nlm> [-o out.json]\n"; return 0; }
        else if (in.empty()) in = a;
        else { std::cerr << "nlmdump: unexpected argument '" << a << "'\n"; return 2; }
    }
    if (in.empty()) { std::cerr << "usage: nlmdump <file.nlm> [-o out.json]\n"; return 2; }
    auto m = netlab::model::load_file(in);
    if (!m) { std::cerr << "nlmdump: " << in << ": " << m.error().to_string() << "\n"; return 1; }
    const auto text = netlab::model::json::to_json(*m) + "\n";
    if (out.empty()) { std::cout << text; return 0; }
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    f << text;
    if (!f) { std::cerr << "nlmdump: cannot write " << out << "\n"; return 1; }
    return 0;
}
