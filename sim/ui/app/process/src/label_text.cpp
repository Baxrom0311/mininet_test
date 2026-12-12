#include "netlab/ui/process/label_text.hpp"

namespace netlab::ui::proc {

QString label_of(const std::string& s) {
    if (s.size() <= kMaxLabelBytes) return QString::fromStdString(s);
    // Back off to a UTF-8 character boundary, so that a cut never produces a half character. A
    // continuation byte is 10xxxxxx; there are at most three of them to skip back over.
    std::size_t cut = kMaxLabelBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0U) == 0x80U) --cut;
    return QString::fromStdString(s.substr(0, cut)) + QStringLiteral("\xE2\x80\xA6");
}

}  // namespace netlab::ui::proc
