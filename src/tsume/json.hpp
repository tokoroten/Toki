#pragma once

#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Just enough JSON for one question per line: a flat object whose values
// are scalars or arrays of strings. Everything else is refused.
namespace tsume::json {

inline std::string quote(std::string_view text) {
    static constexpr char hex[] = "0123456789abcdef";
    std::string s = "\"";
    for (char c : text) {
        auto u = static_cast<unsigned char>(c);
        if (c=='"' || c=='\\') { s += '\\'; s += c; }
        else if (u<32) { s += "\\u00"; s += hex[u>>4]; s += hex[u&15]; }
        else s += c;
    }
    return s+'"';
}

struct Value {
    enum Type { Null, Bool, Number, String, Strings } type = Null;
    bool flag = false;
    std::string text;               // decoded string, or a number as written
    std::vector<std::string> items; // array of strings

    // Echo of a scalar (used for the id).
    std::string dump() const {
        return type==Null ? "null" : type==Bool ? (flag ? "true" : "false") :
               type==String ? quote(text) : text;
    }
    std::optional<std::uint64_t> integer() const {
        std::uint64_t n;
        auto last = text.data()+text.size();
        if (type!=Number) return {};
        auto [end,err] = std::from_chars(text.data(),last,n);
        if (err!=std::errc() || end!=last) return {};
        return n;
    }
};

class Parser {
    std::string_view s;
    std::size_t i = 0;

    void space() { while (i<s.size() && (s[i]==' ' || s[i]=='\t' || s[i]=='\r')) ++i; }
    bool take(char c) {
        space();
        if (i>=s.size() || s[i]!=c) return false;
        ++i;
        return true;
    }
    bool hex(unsigned& u) {
        if (s.size()-i<4) return false;
        auto [end,err] = std::from_chars(s.data()+i,s.data()+i+4,u,16);
        if (err!=std::errc() || end!=s.data()+i+4) return false;
        i += 4;
        return true;
    }
    static void utf8(std::string& out, unsigned u) {
        auto tail = [&](int shift) { out += char(0x80|((u>>shift)&63)); };
        if (u<0x80) out += char(u);
        else if (u<0x800) { out += char(0xc0|(u>>6)); tail(0); }
        else if (u<0x10000) { out += char(0xe0|(u>>12)); tail(6); tail(0); }
        else { out += char(0xf0|(u>>18)); tail(12); tail(6); tail(0); }
    }
    bool string(std::string& out) {
        if (!take('"')) return false;
        while (i<s.size()) {
            char c = s[i++];
            if (c=='"') return true;
            if (static_cast<unsigned char>(c)<32) return false;
            if (c!='\\') { out += c; continue; }
            if (i>=s.size()) return false;
            static constexpr std::string_view from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
            c = s[i++];
            if (auto at = from.find(c); at!=from.npos) { out += to[at]; continue; }
            unsigned u, low;
            if (c!='u' || !hex(u) || (u>=0xdc00 && u<0xe000)) return false;
            if (u>=0xd800 && u<0xdc00) {
                if (s.substr(i,2)!="\\u" || (i+=2, !hex(low)) || low<0xdc00 || low>=0xe000) return false;
                u = 0x10000+((u-0xd800)<<10)+(low-0xdc00);
            }
            utf8(out,u);
        }
        return false;
    }
    // The JSON grammar of a number, so that an echoed id stays valid.
    bool number(std::string& out) {
        const auto start = i;
        auto digits = [&] {
            const auto first = i;
            while (i<s.size() && s[i]>='0' && s[i]<='9') ++i;
            return i-first;
        };
        if (i<s.size() && s[i]=='-') ++i;
        const bool zero = i<s.size() && s[i]=='0';
        const auto n = digits();
        if (!n || (zero && n>1)) return false;
        if (i<s.size() && s[i]=='.') { ++i; if (!digits()) return false; }
        if (i<s.size() && (s[i]=='e' || s[i]=='E')) {
            ++i;
            if (i<s.size() && (s[i]=='+' || s[i]=='-')) ++i;
            if (!digits()) return false;
        }
        out = s.substr(start,i-start);
        return true;
    }
    bool value(Value& v) {
        space();
        if (i>=s.size()) return false;
        auto word = [&](std::string_view w) {
            if (s.substr(i,w.size())!=w) return false;
            i += w.size();
            return true;
        };
        if (s[i]=='"') { v.type = Value::String; return string(v.text); }
        if (word("null")) return true;
        if (word("true")) { v.type = Value::Bool; v.flag = true; return true; }
        if (word("false")) { v.type = Value::Bool; return true; }
        if (s[i]!='[') { v.type = Value::Number; return number(v.text); }
        ++i;
        v.type = Value::Strings;
        if (take(']')) return true;
        do {
            v.items.emplace_back();
            if (!string(v.items.back())) return false;
        } while (take(','));
        return take(']');
    }
public:
    explicit Parser(std::string_view text) : s(text) {}
    // Also false for a repeated key. Fields read before the error remain in out.
    bool object(std::map<std::string,Value>& out) {
        if (!take('{')) return false;
        if (!take('}')) {
            do {
                std::string key;
                Value v;
                if (!string(key) || !take(':') || !value(v)) return false;
                if (!out.emplace(std::move(key),std::move(v)).second) return false;
            } while (take(','));
            if (!take('}')) return false;
        }
        space();
        return i==s.size();
    }
};
}  // namespace tsume::json
