/*
 * minijson.h — tiny recursive-descent JSON parser + serializer helpers.
 * Dependency free, exception free (parse() returns false on malformed input).
 * Only the subset needed by the rc-phase-scan service is exercised, but the
 * parser handles arbitrary nesting and unicode escapes as pass-through.
 */
#ifndef RCSOLVER_MINIJSON_H
#define RCSOLVER_MINIJSON_H

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace minijson {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;  // sorted; lookup helpers only

    bool isObject() const { return type == Object; }
    bool isArray() const { return type == Array; }
    bool isString() const { return type == String; }
    bool isNumber() const { return type == Number; }

    const Value *find(const std::string &key) const {
        if (type != Object) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    std::string asString(const std::string &def = "") const {
        if (type == String) return str;
        if (type == Number) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.17g", num);
            return buf;
        }
        if (type == Bool) return b ? "true" : "false";
        return def;
    }

    double asNumber(double def = 0.0) const {
        if (type == Number) return num;
        if (type == String) {
            try {
                size_t used = 0;
                double d = std::stod(str, &used);
                if (used > 0) return d;
            } catch (...) {
            }
        }
        if (type == Bool) return b ? 1.0 : 0.0;
        return def;
    }

    int asInt(int def = 0) const { return static_cast<int>(std::lround(asNumber(def))); }
};

class Parser {
public:
    explicit Parser(const std::string &s) : s_(s) {}

    bool parse(Value *out) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return pos_ >= s_.size();
    }

private:
    const std::string &s_;
    size_t pos_ = 0;

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char get() { return pos_ < s_.size() ? s_[pos_++] : '\0'; }

    void skipWs() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' ||
                s_[pos_] == '\r'))
            ++pos_;
    }

    bool parseValue(Value *v) {
        skipWs();
        char c = peek();
        if (c == '{') return parseObject(v);
        if (c == '[') return parseArray(v);
        if (c == '"') { v->type = Value::String; return parseString(&v->str); }
        if (c == 't') return parseLiteral("true", Value::Bool, v, true);
        if (c == 'f') return parseLiteral("false", Value::Bool, v, false);
        if (c == 'n') return parseNull(v);
        return parseNumber(v);
    }

    bool parseLiteral(const char *lit, Value::Type t, Value *v, bool bval) {
        size_t n = std::strlen(lit);
        if (s_.compare(pos_, n, lit) != 0) return false;
        pos_ += n;
        v->type = t;
        v->b = bval;
        return true;
    }

    bool parseNull(Value *v) {
        if (s_.compare(pos_, 4, "null") != 0) return false;
        pos_ += 4;
        v->type = Value::Null;
        return true;
    }

    bool parseNumber(Value *v) {
        size_t start = pos_;
        if (peek() == '-') get();
        while (pos_ < s_.size()) {
            char c = peek();
            if (std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == 'e' ||
                c == 'E' || c == '+' || c == '-')
                get();
            else
                break;
        }
        if (pos_ == start) return false;
        v->type = Value::Number;
        try {
            v->num = std::stod(s_.substr(start, pos_ - start));
        } catch (...) {
            return false;
        }
        return std::isfinite(v->num);
    }

    bool parseString(std::string *out) {
        if (get() != '"') return false;
        while (true) {
            char c = get();
            if (c == '\0') return false;
            if (c == '"') return true;
            if (c == '\\') {
                char e = get();
                switch (e) {
                    case '"': out->push_back('"'); break;
                    case '\\': out->push_back('\\'); break;
                    case '/': out->push_back('/'); break;
                    case 'b': out->push_back('\b'); break;
                    case 'f': out->push_back('\f'); break;
                    case 'n': out->push_back('\n'); break;
                    case 'r': out->push_back('\r'); break;
                    case 't': out->push_back('\t'); break;
                    case 'u': {
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = get();
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) out->push_back(static_cast<char>(code));
                        else {
                            /* encode as UTF-8 (handles BMP; surrogate pairs
                             * are rare in bit strings and pass through) */
                            if (code < 0x800) {
                                out->push_back(static_cast<char>(0xC0 | (code >> 6)));
                                out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
                            } else {
                                out->push_back(static_cast<char>(0xE0 | (code >> 12)));
                                out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                                out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
                            }
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out->push_back(c);
            }
        }
    }

    bool parseArray(Value *v) {
        v->type = Value::Array;
        get();  // [
        skipWs();
        if (peek() == ']') { get(); return true; }
        while (true) {
            Value item;
            if (!parseValue(&item)) return false;
            v->arr.push_back(std::move(item));
            skipWs();
            char c = get();
            if (c == ',') { skipWs(); continue; }
            if (c == ']') return true;
            return false;
        }
    }

    bool parseObject(Value *v) {
        v->type = Value::Object;
        get();  // {
        skipWs();
        if (peek() == '}') { get(); return true; }
        while (true) {
            skipWs();
            if (peek() != '"') return false;
            std::string key;
            if (!parseString(&key)) return false;
            skipWs();
            if (get() != ':') return false;
            Value val;
            if (!parseValue(&val)) return false;
            v->obj.emplace(std::move(key), std::move(val));
            skipWs();
            char c = get();
            if (c == ',') continue;
            if (c == '}') return true;
            return false;
        }
    }
};

inline bool parse(const std::string &text, Value *out) {
    Parser p(text);
    return p.parse(out);
}

inline std::string escape(const std::string &s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned>(c));
                    o += buf;
                } else {
                    o.push_back(c);
                }
        }
    }
    return o;
}

inline std::string num(double x) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.17g", x);
    return buf;
}

inline std::string qstr(const std::string &s) { return "\"" + escape(s) + "\""; }

}  // namespace minijson

#endif
