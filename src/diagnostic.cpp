#include "diagnostic.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace qy {

namespace {

constexpr int kTabWidth = 4;

uint32_t decode_utf8(std::string_view s, size_t& i) {
    auto lead = static_cast<unsigned char>(s[i]);
    size_t len = utf8_char_len(lead);
    uint32_t cp = len == 1 ? lead : len == 2 ? (lead & 0x1F) : len == 3 ? (lead & 0x0F) : (lead & 0x07);
    ++i;
    for (size_t k = 1; k < len && i < s.size(); ++k, ++i) {
        cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
    }
    return cp;
}

// 터미널에서 두 칸을 차지하는 문자 (한글, 한자, 전각 문자)
bool is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6);
}

int display_width(std::string_view s) {
    int width = 0;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\t') {
            width += kTabWidth;
            ++i;
            continue;
        }
        width += is_wide(decode_utf8(s, i)) ? 2 : 1;
    }
    return width;
}

std::string expand_tabs(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '\t') {
            out.append(kTabWidth, ' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace

void Diagnostics::error(Span span, std::string_view message, std::string_view help) {
    ++errors_;
    pending_.push_back({false, true, span, std::string(message), std::string(help)});
}

void Diagnostics::error(std::string_view message) {
    ++errors_;
    pending_.push_back({false, false, {}, std::string(message), {}});
}

void Diagnostics::warning(Span span, std::string_view message, std::string_view help) {
    ++warnings_;
    pending_.push_back({true, true, span, std::string(message), std::string(help)});
}

void Diagnostics::sort_pending() {
    // 같은 위치의 에러는 보고한 순서를 유지한다. 위치가 없는 에러는 뒤로 보낸다
    std::stable_sort(pending_.begin(), pending_.end(), [](const Message& a, const Message& b) {
        if (a.has_loc != b.has_loc) return a.has_loc;
        return a.span.start < b.span.start;
    });
}

void Diagnostics::flush() {
    sort_pending();
    for (const Message& m : pending_) {
        // 에러가 있으면 경고는 보여 주지 않는다. 에러를 고치는 동안 출력이 길어지지 않게 하고,
        // 에러 때문에 생긴 엉뚱한 경고가 섞이지 않게 하기 위해서다.
        if (m.is_warning && has_errors()) continue;
        std::fputs(render(m).c_str(), stderr);
    }
    pending_.clear();
}

std::vector<Diagnostics::Message> Diagnostics::take() {
    sort_pending();
    std::vector<Message> out = std::move(pending_);
    pending_.clear();
    return out;
}

std::string Diagnostics::render(const Message& m) const {
    if (!m.has_loc) return sources_.at(0).path() + ": error: " + m.message + "\n";
    std::string_view kind = m.is_warning ? "warning" : "error";
    std::string_view message = m.message;
    std::string_view help = m.help;
    Span span = m.span;
    const SourceFile& src_ = sources_.find(span.start);
    auto [line, col] = src_.line_col(span.start);
    std::string out = src_.path() + ":" + std::to_string(line) + ":" + std::to_string(col) + ": " +
                      std::string(kind) + ": " + std::string(message) + "\n";

    std::string_view text = src_.line_text(line);
    uint32_t base = src_.line_start(line);
    size_t rel_start = std::min<size_t>(span.start - base, text.size());
    size_t rel_end = std::clamp<size_t>(span.end > base ? span.end - base : 0, rel_start, text.size());

    std::string gutter = std::to_string(line);
    std::string blank(gutter.size(), ' ');
    std::string shown = expand_tabs(text);
    int pad = display_width(text.substr(0, rel_start));
    int marks = std::max(1, display_width(text.substr(rel_start, rel_end - rel_start)));

    out += " " + gutter + " | " + shown + "\n";
    out += " " + blank + " | " + std::string(pad, ' ') + std::string(marks, '^') + "\n";
    if (!help.empty()) out += " " + blank + " = help: " + std::string(help) + "\n";
    return out;
}

}  // namespace qy
