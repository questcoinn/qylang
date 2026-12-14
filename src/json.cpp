#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace qy::json {

const Value* Value::get(std::string_view key) const {
    if (kind_ != Kind::Object) return nullptr;
    for (const Member& m : members_) {
        if (m.first == key) return &m.second;
    }
    return nullptr;
}

Value& Value::push(Value v) {
    items_.push_back(std::move(v));
    return *this;
}

Value& Value::set(std::string key, Value v) {
    for (Member& m : members_) {
        if (m.first == key) {
            m.second = std::move(v);
            return *this;
        }
    }
    members_.push_back({std::move(key), std::move(v)});
    return *this;
}

namespace {

void dump_string(std::string_view s, std::string& out) {
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(c);  // UTF-8은 그대로 쓴다
                }
        }
    }
    out.push_back('"');
}

}  // namespace

std::string Value::dump() const {
    std::string out;
    dump_to(out);
    return out;
}

void Value::dump_to(std::string& out) const {
    switch (kind_) {
        case Kind::Null: out += "null"; break;
        case Kind::Bool: out += bool_ ? "true" : "false"; break;
        case Kind::Number: {
            char buf[32];
            // 줄 번호나 요청 id 같은 정수는 소수점 없이 쓴다
            if (std::trunc(number_) == number_ && std::fabs(number_) < 1e15) {
                std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(number_));
            } else {
                std::snprintf(buf, sizeof buf, "%.17g", number_);
            }
            out += buf;
            break;
        }
        case Kind::String: dump_string(string_, out); break;
        case Kind::Array:
            out.push_back('[');
            for (size_t i = 0; i < items_.size(); ++i) {
                if (i) out.push_back(',');
                items_[i].dump_to(out);
            }
            out.push_back(']');
            break;
        case Kind::Object:
            out.push_back('{');
            for (size_t i = 0; i < members_.size(); ++i) {
                if (i) out.push_back(',');
                dump_string(members_[i].first, out);
                out.push_back(':');
                members_[i].second.dump_to(out);
            }
            out.push_back('}');
            break;
    }
}

namespace {

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    std::optional<Value> parse_document() {
        std::optional<Value> v = value(0);
        skip_ws();
        if (!v || pos_ != s_.size()) return std::nullopt;
        return v;
    }

private:
    // 깊게 중첩된 입력으로 스택이 넘치지 않게 막는다
    static constexpr int kMaxDepth = 256;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }

    bool eat(char c) {
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool word(std::string_view w) {
        if (s_.substr(pos_, w.size()) != w) return false;
        pos_ += w.size();
        return true;
    }

    std::optional<Value> value(int depth) {
        if (depth > kMaxDepth) return std::nullopt;
        skip_ws();
        if (pos_ >= s_.size()) return std::nullopt;
        char c = s_[pos_];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') {
            std::optional<std::string> s = string();
            if (!s) return std::nullopt;
            return Value(std::move(*s));
        }
        if (word("null")) return Value();
        if (word("true")) return Value(true);
        if (word("false")) return Value(false);
        return number();
    }

    std::optional<Value> object(int depth) {
        ++pos_;
        Value obj = Value::object();
        if (eat('}')) return obj;
        do {
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != '"') return std::nullopt;
            std::optional<std::string> key = string();
            if (!key || !eat(':')) return std::nullopt;
            std::optional<Value> v = value(depth + 1);
            if (!v) return std::nullopt;
            obj.set(std::move(*key), std::move(*v));
        } while (eat(','));
        if (!eat('}')) return std::nullopt;
        return obj;
    }

    std::optional<Value> array(int depth) {
        ++pos_;
        Value arr = Value::array();
        if (eat(']')) return arr;
        do {
            std::optional<Value> v = value(depth + 1);
            if (!v) return std::nullopt;
            arr.push(std::move(*v));
        } while (eat(','));
        if (!eat(']')) return std::nullopt;
        return arr;
    }

    std::optional<Value> number() {
        size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        auto digits = [&] {
            size_t from = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            return pos_ > from;
        };
        if (!digits()) return std::nullopt;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (!digits()) return std::nullopt;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (!digits()) return std::nullopt;
        }
        std::string text(s_.substr(start, pos_ - start));
        return Value(std::strtod(text.c_str(), nullptr));
    }

    std::optional<uint32_t> hex4() {
        if (pos_ + 4 > s_.size()) return std::nullopt;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return std::nullopt;
        }
        return v;
    }

    static void append_utf8(uint32_t cp, std::string& out) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    std::optional<std::string> string() {
        ++pos_;  // 여는 따옴표
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) return std::nullopt;
            char e = s_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::optional<uint32_t> cp = hex4();
                    if (!cp) return std::nullopt;
                    // UTF-16 대리 쌍(😀)은 한 글자로 합친다
                    if (*cp >= 0xD800 && *cp <= 0xDBFF && s_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        std::optional<uint32_t> lo = hex4();
                        if (!lo || *lo < 0xDC00 || *lo > 0xDFFF) return std::nullopt;
                        *cp = 0x10000 + ((*cp - 0xD800) << 10) + (*lo - 0xDC00);
                    }
                    append_utf8(*cp, out);
                    break;
                }
                default: return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::string_view s_;
    size_t pos_ = 0;
};

}  // namespace

std::optional<Value> parse(std::string_view text) { return Parser(text).parse_document(); }

}  // namespace qy::json
