#pragma once
#include "logic.h"

// RFC3339 as emitted by the backend; no local-time or platform timegm dependency.
inline std::optional<double> utc_seconds(const std::string& s) {
    if (s.size() < 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':') return {};
    const auto number = [&](size_t at, size_t count) {
        int value = 0;
        if (at + count > s.size()) return -1;
        for (size_t i = at; i < at + count; ++i) {
            if (s[i] < '0' || s[i] > '9') return -1;
            value = value * 10 + s[i] - '0';
        }
        return value;
    };
    int year = number(0, 4);
    const int month = number(5, 2), day = number(8, 2);
    const int hour = number(11, 2), minute = number(14, 2), second = number(17, 2);
    if (year < 1970 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59) return {};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    const int lengths[] = {31, leap ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day > lengths[month - 1]) return {};
    size_t pos = 19;
    double fraction = 0, place = 0.1;
    if (s[pos] == '.') {
        const size_t first = ++pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            fraction += (s[pos++] - '0') * place; place *= 0.1;
        }
        if (pos == first) return {};
    }
    int offset = 0;
    if (pos < s.size() && s[pos] == 'Z' && pos + 1 == s.size()) {}
    else if (pos + 6 == s.size() && (s[pos] == '+' || s[pos] == '-') && s[pos + 3] == ':') {
        const int h = number(pos + 1, 2), m = number(pos + 4, 2);
        if (h < 0 || h > 23 || m < 0 || m > 59) return {};
        offset = (h * 60 + m) * 60 * (s[pos] == '+' ? 1 : -1);
    } else return {};
    year -= month <= 2;
    const int era = year / 400, yoe = year - era * 400;
    const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<double>(era * 146097 + doe - 719468) * 86400 + hour * 3600 + minute * 60 + second + fraction - offset;
}

inline std::optional<Instruction> recent_instruction(const json& response, double wall_now, double max_age) {
    const json data = response_data(response);
    for (const auto& candidate : {data, data.is_object() && data.contains("instruction") ? data["instruction"] : json(), response}) {
        if (!candidate.is_object() || !candidate.contains("action")) continue;
        const auto timestamp = utc_seconds(json_string(candidate, "createdAt"));
        if (!timestamp || wall_now - *timestamp > max_age || *timestamp - wall_now > 5) return {};
        return parse_instruction(candidate);
    }
    return {};
}
