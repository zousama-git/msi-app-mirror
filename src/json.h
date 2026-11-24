#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <variant>
#include <charconv>
#include <cstdlib>
#include <sstream>
#include <iomanip>

namespace json {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

struct Value {
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
    Storage data{nullptr};

    Value() = default;
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(int i) : data(static_cast<double>(i)) {}
    Value(int64_t i) : data(static_cast<double>(i)) {}
    Value(size_t i) : data(static_cast<double>(i)) {}
    Value(double d) : data(d) {}
    Value(const char* s) : data(std::string(s ? s : "")) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool isBool() const { return std::holds_alternative<bool>(data); }
    bool isNumber() const { return std::holds_alternative<double>(data); }
    bool isString() const { return std::holds_alternative<std::string>(data); }
    bool isArray() const { return std::holds_alternative<Array>(data); }
    bool isObject() const { return std::holds_alternative<Object>(data); }

    bool asBool(bool def = false) const {
        if (auto* p = std::get_if<bool>(&data)) return *p;
        return def;
    }
    double asDouble(double def = 0.0) const {
        if (auto* p = std::get_if<double>(&data)) return *p;
        if (auto* s = std::get_if<std::string>(&data)) {
            char* end = nullptr;
            double v = std::strtod(s->c_str(), &end);
            if (end != s->c_str()) return v;
        }
        return def;
    }
    int asInt(int def = 0) const { return static_cast<int>(asDouble(def)); }
    int64_t asInt64(int64_t def = 0) const { return static_cast<int64_t>(asDouble(static_cast<double>(def))); }
    std::string asString(std::string def = {}) const {
        if (auto* p = std::get_if<std::string>(&data)) return *p;
        return def;
    }
    const Array& asArray() const {
        static const Array empty;
        if (auto* p = std::get_if<Array>(&data)) return *p;
        return empty;
    }
    const Object& asObject() const {
        static const Object empty;
        if (auto* p = std::get_if<Object>(&data)) return *p;
        return empty;
    }
    Array& asArrayMut() {
        if (!isArray()) data = Array{};
        return std::get<Array>(data);
    }
    Object& asObjectMut() {
        if (!isObject()) data = Object{};
        return std::get<Object>(data);
    }

    const Value& operator[](const std::string& key) const {
        static const Value nullVal;
        if (auto* o = std::get_if<Object>(&data)) {
            auto it = o->find(key);
            if (it != o->end()) return it->second;
        }
        return nullVal;
    }
    Value& operator[](const std::string& key) {
        if (!isObject()) data = Object{};
        return std::get<Object>(data)[key];
    }
    bool contains(const std::string& key) const {
        if (auto* o = std::get_if<Object>(&data)) return o->find(key) != o->end();
        return false;
    }
};

inline void escapeString(std::ostringstream& os, const std::string& s) {
    os << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  os << "\\\""; break;
            case '\\': os << "\\\\"; break;
            case '\b': os << "\\b"; break;
            case '\f': os << "\\f"; break;
            case '\n': os << "\\n"; break;
            case '\r': os << "\\r"; break;
            case '\t': os << "\\t"; break;
            default:
                if (c < 0x20) {
                    os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
                } else {
                    os << static_cast<char>(c);
                }
        }
    }
    os << '"';
}

inline void serializeImpl(std::ostringstream& os, const Value& v) {
    if (v.isNull()) {
        os << "null";
    } else if (v.isBool()) {
        os << (v.asBool() ? "true" : "false");
    } else if (v.isNumber()) {
        double d = v.asDouble();
        int64_t i = static_cast<int64_t>(d);
        if (static_cast<double>(i) == d && d >= -9007199254740991.0 && d <= 9007199254740991.0) {
            os << i;
        } else {
            os << std::setprecision(12) << d;
        }
    } else if (v.isString()) {
        escapeString(os, v.asString());
    } else if (v.isArray()) {
        os << '[';
        const auto& arr = v.asArray();
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) os << ',';
            serializeImpl(os, arr[i]);
        }
        os << ']';
    } else if (v.isObject()) {
        os << '{';
        const auto& obj = v.asObject();
        bool first = true;
        for (const auto& [k, val] : obj) {
            if (!first) os << ',';
            first = false;
            escapeString(os, k);
            os << ':';
            serializeImpl(os, val);
        }
        os << '}';
    }
}

inline std::string stringify(const Value& v) {
    std::ostringstream os;
    serializeImpl(os, v);
    return os.str();
}

class Parser {
public:
    explicit Parser(std::string_view src) : m_src(src) {}

    Value parse() {
        skipWs();
        return parseValue();
    }

private:
    std::string_view m_src;
    size_t m_pos{0};

    void skipWs() {
        while (m_pos < m_src.size()) {
            char c = m_src[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++m_pos;
            else break;
        }
    }

    char peek() const { return m_pos < m_src.size() ? m_src[m_pos] : '\0'; }
    char get() { return m_pos < m_src.size() ? m_src[m_pos++] : '\0'; }

    Value parseValue() {
        skipWs();
        char c = peek();
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return Value(parseString());
        if (c == 't') { m_pos += 4; return Value(true); }
        if (c == 'f') { m_pos += 5; return Value(false); }
        if (c == 'n') { m_pos += 4; return Value(nullptr); }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        return Value(nullptr);
    }

    std::string parseString() {
        std::string out;
        if (get() != '"') return out;
        while (m_pos < m_src.size()) {
            char c = get();
            if (c == '"') break;
            if (c == '\\' && m_pos < m_src.size()) {
                char esc = get();
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (m_pos + 4 <= m_src.size()) {
                            unsigned int cp = 0;
                            for (int i = 0; i < 4; ++i) {
                                char h = m_src[m_pos++];
                                cp <<= 4;
                                if (h >= '0' && h <= '9') cp |= (h - '0');
                                else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                            }
                            if (cp < 0x80) out.push_back(static_cast<char>(cp));
                            else if (cp < 0x800) {
                                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            } else {
                                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            }
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    Value parseNumber() {
        size_t start = m_pos;
        if (peek() == '-') ++m_pos;
        while (m_pos < m_src.size()) {
            char c = m_src[m_pos];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') ++m_pos;
            else break;
        }
        std::string token(m_src.substr(start, m_pos - start));
        return Value(std::strtod(token.c_str(), nullptr));
    }

    Value parseArray() {
        Array arr;
        get(); // '['
        skipWs();
        if (peek() == ']') { get(); return Value(std::move(arr)); }
        while (m_pos < m_src.size()) {
            arr.push_back(parseValue());
            skipWs();
            char c = peek();
            if (c == ',') { get(); continue; }
            if (c == ']') { get(); break; }
            break;
        }
        return Value(std::move(arr));
    }

    Value parseObject() {
        Object obj;
        get(); // '{'
        skipWs();
        if (peek() == '}') { get(); return Value(std::move(obj)); }
        while (m_pos < m_src.size()) {
            skipWs();
            if (peek() != '"') break;
            std::string key = parseString();
            skipWs();
            if (peek() == ':') get();
            obj[std::move(key)] = parseValue();
            skipWs();
            char c = peek();
            if (c == ',') { get(); continue; }
            if (c == '}') { get(); break; }
            break;
        }
        return Value(std::move(obj));
    }
};

inline Value parse(std::string_view src) {
    return Parser(src).parse();
}

} // namespace json
