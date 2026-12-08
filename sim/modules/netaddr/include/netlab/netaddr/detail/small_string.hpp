#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace netlab::netaddr {

// Fixed-capacity text buffer so address formatting can run in constant expressions.
// Output longer than N characters is silently cut; every type picks N to fit its longest form.
template <std::size_t N>
class SmallString {
public:
    constexpr SmallString() = default;
    constexpr std::size_t size() const { return len_; }
    constexpr std::string_view view() const { return std::string_view{buf_, len_}; }
    std::string str() const { return std::string(view()); }

    constexpr void push(char c) {
        if (len_ < N) buf_[len_++] = c;
    }
    constexpr void append(std::string_view s) {
        for (char c : s) push(c);
    }
    constexpr void dec(std::uint64_t v) {
        char tmp[20];
        std::size_t n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + static_cast<int>(v % 10));
            v /= 10;
        } while (v != 0);
        while (n > 0) push(tmp[--n]);
    }
    constexpr void hex(std::uint64_t v, unsigned min_digits, bool upper = false) {
        char tmp[16];
        std::size_t n = 0;
        do {
            auto d = static_cast<int>(v & 0xF);
            tmp[n++] = static_cast<char>(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
            v >>= 4;
        } while (v != 0);
        while (n < min_digits && n < 16) tmp[n++] = '0';
        while (n > 0) push(tmp[--n]);
    }
    constexpr bool operator==(std::string_view s) const { return view() == s; }

private:
    char buf_[N + 1]{};
    std::size_t len_ = 0;
};

}  // namespace netlab::netaddr
