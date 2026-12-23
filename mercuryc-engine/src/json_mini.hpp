#pragma once

#include <cctype>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace mc::json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array() const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    const Value* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    std::string as_string(const std::string& def = "") const {
        return type == Type::String ? str : def;
    }
    double as_double(double def = 0.0) const {
        return type == Type::Number ? num : def;
    }
    int as_int(int def = 0) const {
        return type == Type::Number ? static_cast<int>(num) : def;
    }
    bool as_bool(bool def = false) const {
        return type == Type::Bool ? b : def;
    }
};

class Parser {
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    char peek() {
        skip_ws();
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }

    std::string parse_string() {
        if (s_[pos_] != '"') throw std::runtime_error("Expected '\"'");
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (c == '\\' && pos_ < s_.size()) {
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
                        if (pos_ + 4 <= s_.size()) {
                            unsigned int cp = static_cast<unsigned int>(std::strtoul(s_.substr(pos_, 4).c_str(), nullptr, 16));
                            pos_ += 4;
                            if (cp < 0x80) {
                                out.push_back(static_cast<char>(cp));
                            } else if (cp < 0x800) {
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
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("Unterminated JSON string");
    }

public:
    explicit Parser(const std::string& src) : s_(src) {
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    Value parse() {
        char c = peek();
        if (c == '\0') return Value{};
        if (c == '{') {
            ++pos_;
            Value v;
            v.type = Type::Object;
            if (peek() == '}') { ++pos_; return v; }
            while (true) {
                if (peek() != '"') throw std::runtime_error("Expected object key");
                std::string k = parse_string();
                if (peek() != ':') throw std::runtime_error("Expected ':'");
                ++pos_;
                v.obj[std::move(k)] = parse();
                char nxt = peek();
                if (nxt == '}') { ++pos_; break; }
                if (nxt != ',') throw std::runtime_error("Expected ',' or '}'");
                ++pos_;
            }
            return v;
        }
        if (c == '[') {
            ++pos_;
            Value v;
            v.type = Type::Array;
            if (peek() == ']') { ++pos_; return v; }
            while (true) {
                v.arr.push_back(parse());
                char nxt = peek();
                if (nxt == ']') { ++pos_; break; }
                if (nxt != ',') throw std::runtime_error("Expected ',' or ']'");
                ++pos_;
            }
            return v;
        }
        if (c == '"') {
            Value v;
            v.type = Type::String;
            v.str = parse_string();
            return v;
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            Value v;
            v.type = Type::Bool;
            v.b = true;
            return v;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            Value v;
            v.type = Type::Bool;
            v.b = false;
            return v;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            return Value{};
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            const char* start = s_.c_str() + pos_;
            char* endp = nullptr;
            double d = std::strtod(start, &endp);
            if (endp == start) throw std::runtime_error("Invalid JSON number");
            pos_ = static_cast<size_t>(endp - s_.c_str());
            Value v;
            v.type = Type::Number;
            v.num = d;
            return v;
        }
        throw std::runtime_error("Unexpected character in JSON");
    }
};

inline Value parse(const std::string& src) {
    return Parser(src).parse();
}

} // namespace mc::json
