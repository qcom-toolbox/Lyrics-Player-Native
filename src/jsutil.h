// JavaScript number <-> string semantics the page relies on.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

// parseFloat(): leading whitespace, then the longest numeric prefix; NaN if none.
inline double jsParseFloat(const std::string& s) {
    size_t i = s.find_first_not_of(" \t\n\r\f\v");
    if (i == std::string::npos) return std::numeric_limits<double>::quiet_NaN();
    const char* start = s.c_str() + i;
    if (std::string(start).rfind("Infinity", 0) == 0) return INFINITY;
    if (std::string(start).rfind("+Infinity", 0) == 0) return INFINITY;
    if (std::string(start).rfind("-Infinity", 0) == 0) return -INFINITY;
    // strtod also accepts hex and "inf"/"nan", which parseFloat doesn't.
    size_t j = i;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) j++;
    size_t digitsStart = j;
    while (j < s.size() && isdigit(static_cast<unsigned char>(s[j]))) j++;
    if (j < s.size() && s[j] == '.') {
        j++;
        while (j < s.size() && isdigit(static_cast<unsigned char>(s[j]))) j++;
    }
    if (j == digitsStart || (j == digitsStart + 1 && s[digitsStart] == '.'))
        return std::numeric_limits<double>::quiet_NaN();
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
        size_t k = j + 1;
        if (k < s.size() && (s[k] == '+' || s[k] == '-')) k++;
        if (k < s.size() && isdigit(static_cast<unsigned char>(s[k]))) {
            while (k < s.size() && isdigit(static_cast<unsigned char>(s[k]))) k++;
            j = k;
        }
    }
    return std::strtod(s.substr(i, j - i).c_str(), nullptr);
}

// Number(s) for an <input type="range"> or stored string.
inline double jsNumber(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\n\r");
    if (b == std::string::npos) return 0;
    size_t e = s.find_last_not_of(" \t\n\r");
    std::string t = s.substr(b, e - b + 1);
    char* end = nullptr;
    double d = std::strtod(t.c_str(), &end);
    if (end && *end == 0) return d;
    return std::numeric_limits<double>::quiet_NaN();
}

// String(number): shortest form that round-trips.
inline std::string jsString(double d) {
    if (std::isnan(d)) return "NaN";
    if (std::isinf(d)) return d > 0 ? "Infinity" : "-Infinity";
    if (d == 0) return "0";
    char buf[40];
    for (int p = 1; p <= 17; p++) {
        snprintf(buf, sizeof buf, "%.*g", p, d);
        if (std::strtod(buf, nullptr) == d) break;
    }
    std::string s = buf;
    // %g writes 1e+21 style; JS writes plain digits below 1e21.
    auto epos = s.find('e');
    if (epos != std::string::npos) {
        int exp = std::atoi(s.c_str() + epos + 1);
        if (exp >= -7 && exp < 21) {
            snprintf(buf, sizeof buf, "%.*f", exp < 0 ? 17 : 0, d);
            s = buf;
            if (s.find('.') != std::string::npos) {
                while (!s.empty() && s.back() == '0') s.pop_back();
                if (!s.empty() && s.back() == '.') s.pop_back();
            }
        } else {
            std::string mant = s.substr(0, epos);
            s = mant + "e" + (exp > 0 ? "+" : "-") + std::to_string(std::abs(exp));
        }
    }
    return s;
}
