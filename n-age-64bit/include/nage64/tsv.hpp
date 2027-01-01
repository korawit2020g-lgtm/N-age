#pragma once

#include <charconv>
#include <string>
#include <string_view>
#include <vector>

namespace nage64 {

// Calls row(fields) for each data line of a tab separated table; row returns nullptr or what is wrong.
template <class Row>
bool ReadTsv(std::string_view text, std::string_view header, size_t columns, std::string& error, Row row) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    size_t line_no = 0;
    std::vector<std::string_view> f;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        ++line_no;
        const char* why = nullptr;
        if (line_no == 1) {
            if (line != header) why = "unexpected header";
        } else if (!line.empty() && line.front() != '#') {
            f.clear();
            for (size_t at = 0;;) {
                const size_t tab = line.find('\t', at);
                f.push_back(line.substr(at, tab == std::string_view::npos ? tab : tab - at));
                if (tab == std::string_view::npos) break;
                at = tab + 1;
            }
            why = f.size() != columns ? "wrong number of columns" : row(f);
        }
        if (why != nullptr) {
            error = "line " + std::to_string(line_no) + ": " + why;
            return false;
        }
    }
    if (line_no == 0) error = "empty file";
    return line_no != 0;
}

// A whole number inside [lo, hi].
template <class T>
bool TsvNumber(std::string_view s, long long lo, long long hi, T& out) {
    long long v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || v < lo || v > hi) return false;
    out = static_cast<T>(v);
    return true;
}

// Any number from -limit to limit.
inline bool TsvReal(std::string_view s, double limit, double& out) {
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || !(v >= -limit && v <= limit)) return false;
    out = v;
    return true;
}

} // namespace nage64
