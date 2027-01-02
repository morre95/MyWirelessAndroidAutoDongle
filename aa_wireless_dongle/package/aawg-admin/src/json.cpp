#include "json.h"

#include <charconv>
#include <string_view>

namespace {
void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid JSON value");
}

struct Parser {
    std::string_view input;

    char peek() const { return input.empty() ? '\0' : input.front(); }

    bool take(char c) {
        if (peek() != c) return false;
        input.remove_prefix(1);
        return true;
    }

    void space() {
        while (take(' ') || take('\n') || take('\r') || take('\t')) {
        }
    }

    unsigned hex4() {
        unsigned n = 0;
        require(input.size() >= 4);
        auto r = std::from_chars(input.data(), input.data() + 4, n, 16);
        require(r.ec == std::errc{} && r.ptr == input.data() + 4);
        input.remove_prefix(4);
        return n;
    }

    static void append(std::string &s, unsigned cp) {
        require(cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff));
        if (cp < 128) {
            s += char(cp);
            return;
        }
        int count = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
        s += char((count == 1 ? 0xc0 : count == 2 ? 0xe0 : 0xf0) | (cp >> (6 * count)));
        while (count) s += char(0x80 | ((cp >> (6 * --count)) & 63));
    }

    std::string string() {
        require(take('"'));
        std::string out;
        while (!take('"')) {
            unsigned c = static_cast<unsigned char>(peek());
            require(c >= 32);
            input.remove_prefix(1);
            if (c == '\\') {
                if (take('u')) {
                    unsigned cp = hex4();
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        require(take('\\') && take('u'));
                        unsigned low = hex4();
                        require(low >= 0xdc00 && low <= 0xdfff);
                        cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                    }
                    append(out, cp);
                } else {
                    size_t i = std::string_view("\"\\/bfnrt").find(peek());
                    require(i != std::string_view::npos);
                    out += "\"\\/\b\f\n\r\t"[i];
                    input.remove_prefix(1);
                }
            } else if (c < 128) {
                out += char(c);
            } else {
                require(c >= 0xc2 && c <= 0xf4);
                int count = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
                unsigned cp = c & (63 >> count);
                for (int i = 0; i < count; ++i) {
                    unsigned b = static_cast<unsigned char>(peek());
                    require((b & 0xc0) == 0x80);
                    cp = (cp << 6) | (b & 63);
                    input.remove_prefix(1);
                }
                require(cp >= (count == 1 ? 128u : count == 2 ? 2048u : 65536u));
                append(out, cp);
            }
        }
        return out;
    }

    void digits() {
        require(peek() >= '0' && peek() <= '9');
        while (peek() >= '0' && peek() <= '9') input.remove_prefix(1);
    }

    Json value(int depth) {
        require(depth <= 32);
        space();
        Json v;
        if (take('{')) {
            v.type = Json::Object;
            space();
            if (!take('}')) {
                do {
                    space();
                    std::string key = string();
                    space();
                    require(take(':'));
                    require(v.fields.emplace(key, value(depth + 1)).second);
                } while (take(','));
                require(take('}'));
            }
        } else if (take('[')) {
            v.type = Json::Array;
            space();
            if (!take(']')) {
                do {
                    v.items.push_back(value(depth + 1));
                } while (take(','));
                require(take(']'));
            }
        } else if (peek() == '"') {
            v.type = Json::String;
            v.text = string();
        } else if (input.substr(0, 4) == "true" || input.substr(0, 4) == "null") {
            input.remove_prefix(4);
        } else if (input.substr(0, 5) == "false") {
            input.remove_prefix(5);
        } else {
            auto start = input;
            take('-');
            if (!take('0')) digits();
            if (take('.')) digits();
            if (take('e') || take('E')) {
                if (!take('+')) take('-');
                digits();
            }
            v.type = Json::Number;
            v.text = start.substr(0, start.size() - input.size());
        }
        space();
        return v;
    }
};
} // namespace

Json Json::parse(const std::string &input) {
    Parser parser{input};
    Json v = parser.value(0);
    require(parser.input.empty());
    return v;
}

const std::string &Json::str() const {
    require(type == String);
    return text;
}

int64_t Json::number(int64_t min, int64_t max) const {
    require(type == Number);
    int64_t n = 0;
    auto end = text.data() + text.size();
    auto r = std::from_chars(text.data(), end, n);
    require(r.ec == std::errc{} && r.ptr == end && n >= min && n <= max);
    return n;
}

const std::vector<Json> &Json::array() const {
    require(type == Array);
    return items;
}
