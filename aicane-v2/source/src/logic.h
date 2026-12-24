// Pure decision logic. No hardware, no network, covered by tests/selftest.cpp.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.h"

using json = nlohmann::json;

// ---- parsing helpers ------------------------------------------------------

inline std::optional<double> to_double(const std::string& text) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || !std::isfinite(value)) return {};
    return value;
}

// The server may send numbers as numbers or strings, or omit them.
inline std::optional<double> json_number(const json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end()) return {};
    if (it->is_number()) return it->get<double>();
    if (it->is_string()) return to_double(it->get<std::string>());
    return {};
}

inline std::string json_string(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

// Drops whitespace and lowercases ASCII. UTF-8 bytes pass through.
inline std::string normalize_text(const std::string& text) {
    std::string out;
    for (unsigned char c : text)
        if (c >= 0x80) out += static_cast<char>(c);
        else if (!std::isspace(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

// ---- LiDAR and obstacles --------------------------------------------------

struct LidarFrame {
    int distance_cm, strength;

    bool valid() const {
        return distance_cm >= 20 && distance_cm <= 800 && strength >= cfg::LIDAR_MIN_STRENGTH && strength != 0xFFFF;
    }
};

inline LidarFrame decode_lidar(const uint8_t (&d)[4]) {
    LidarFrame frame{d[0] | d[1] << 8, d[2] | d[3] << 8};
    if (frame.distance_cm < 20 || frame.distance_cm > 800) frame.distance_cm = 0;
    else frame.distance_cm += cfg::LIDAR_OFFSET_CM;
    return frame;
}

enum class Risk { Unknown, Safe, Notice, Warning, Danger };

inline Risk classify_distance(std::optional<int> cm) {
    if (!cm || *cm <= 0) return Risk::Unknown;
    if (*cm <= cfg::DANGER_CM) return Risk::Danger;
    if (*cm <= cfg::WARNING_CM) return Risk::Warning;
    if (*cm <= cfg::NOTICE_CM) return Risk::Notice;
    return Risk::Safe;
}

// Escalate immediately. Clear only after three distinct, less hazardous readings.
struct RangeFilter {
    Risk state=Risk::Unknown;
    double previous=-1;
    int count=0;
    Risk release=Risk::Safe;
    Risk update(std::optional<int> cm, double at) {
        const auto raw=classify_distance(cm);
        if (raw==Risk::Unknown) { previous=-1; count=0; return state=raw; }
        if (at<=previous) return state;
        previous=at;
        if (raw>=state && state!=Risk::Unknown) {
            count=0;
            return state=raw;
        }
        if (state==Risk::Unknown && raw!=Risk::Safe) {
            count=0;
            return state=raw;
        }
        release=count ? std::max(release,raw) : raw;
        if (++count>=3) { state=release; count=0; }
        return state;
    }
};

struct FaultLatch {
    double since=-1;
    bool raised=false;
    bool update(bool fault,double now,double grace) {
        if (!fault) { since=-1; raised=false; return false; }
        if (since<0) since=now;
        if (!raised && now-since>=grace) { raised=true; return true; }
        return false;
    }
};

inline const char* to_string(Risk risk) {
    static const char* names[] = {"unknown", "safe", "notice", "warning", "danger"};
    return names[static_cast<int>(risk)];
}

// ---- IMU and falls --------------------------------------------------------

struct ImuSample {
    double ax, ay, az;  // g
    double gx, gy, gz;  // deg/s
    double temp;        // C

    double magnitude() const { return std::sqrt(ax * ax + ay * ay + az * az); }
    double pitch() const { return std::atan2(ax, std::hypot(ay, az)) * 180 / 3.14159265358979323846; }
    double roll() const { return std::atan2(ay, std::hypot(ax, az)) * 180 / 3.14159265358979323846; }
};

inline bool supported_imu(uint8_t id) { return id == 0x68 || id == 0x70; }
inline ImuSample decode_imu(const uint8_t (&d)[14], uint8_t id = 0x68) {
    const auto word = [&](int i) { return static_cast<int16_t>(d[i] << 8 | d[i + 1]); };
    return {word(0) / 4096.0, word(2) / 4096.0, word(4) / 4096.0,
            word(8) / 131.0,   word(10) / 131.0,  word(12) / 131.0,
            id == 0x70 ? word(6) / 333.87 + 21.0 : word(6) / 340.0 + 36.53};
}

enum class Fall { Normal, Suspected, Detected, NoData };

inline const char* to_string(Fall fall) {
    static const char* names[] = {"normal", "suspected", "detected", "no_data"};
    return names[static_cast<int>(fall)];
}

class FallDetector {
public:
    explicit FallDetector(double hold = cfg::FALL_HOLD) : hold_(hold) {}

    void reset() { phase_ = Phase::Idle; since_ = NONE; }

    Fall update(const ImuSample& s, double now) {
        if (last_!=NONE && (now<=last_ || now-last_>0.25)) {
            if (phase_==Phase::Latched) since_=NONE;
            else reset();
        }
        last_=now;
        const double g = s.magnitude();
        if (!std::isfinite(g) || !std::isfinite(s.pitch()) || !std::isfinite(s.roll())) {
            reset();
            return Fall::NoData;
        }
        const bool tilted = std::abs(s.pitch()) >= cfg::TILT_DEG ||
                            std::abs(s.roll()) >= cfg::TILT_DEG;
        // A single stationary sample during a swing must not complete a drop sequence.
        const bool settled = std::abs(g - 1.0) < 0.25 &&
            std::hypot(s.gx,s.gy,s.gz) < 30.0;
        if (phase_ == Phase::Latched) {
            if (settled && !tilted) {
                if (since_ == NONE) since_ = now;
                if (now - since_ >= hold_) reset();
            } else since_ = NONE;
            return Fall::Normal; // one event until a sustained normal posture
        }
        if (phase_ == Phase::Idle) {
            if (g <= cfg::FREE_FALL_G) { phase_ = Phase::Falling; event_ = now; }
            return phase_ == Phase::Idle ? Fall::Normal : Fall::Suspected;
        }
        if (phase_ == Phase::Falling) {
            if (now - event_ > cfg::FALL_IMPACT_WINDOW) { reset(); return Fall::Normal; }
            if (g >= cfg::IMPACT_G) { phase_ = Phase::Impact; event_ = now; since_ = NONE; }
            return Fall::Suspected;
        }
        if (now - event_ > cfg::FALL_SETTLE_WINDOW) { reset(); return Fall::Normal; }
        if (!tilted || !settled) since_ = NONE;
        else {
            if (since_ == NONE) since_ = now;
            if (now - since_ >= hold_) { phase_ = Phase::Latched; since_ = NONE; return Fall::Detected; }
        }
        return Fall::Suspected;
    }

private:
    static constexpr double NONE = -1;  // clock values are never negative
    enum class Phase { Idle, Falling, Impact, Latched };
    Phase phase_ = Phase::Idle;
    double hold_;
    double since_ = NONE;
    double event_ = 0, last_=NONE;
};

// ---- GPS ------------------------------------------------------------------

struct Location {
    double latitude, longitude;
};

struct GpsReport {
    std::optional<Location> fix;  // empty: the module reports no fix
};

inline std::optional<double> nmea_to_decimal(const std::string& raw, const std::string& dir) {
    if (dir.size() != 1) return {};
    const size_t digits = dir == "N" || dir == "S" ? 2 : dir == "E" || dir == "W" ? 3 : 0;
    if (digits == 0 || raw.size() <= digits) return {};

    const auto degrees = to_double(raw.substr(0, digits));
    const auto minutes = to_double(raw.substr(digits));
    if (!degrees || !minutes || *degrees < 0 || *minutes < 0 || *minutes >= 60) return {};

    const double decimal = *degrees + *minutes / 60;
    return dir == "S" || dir == "W" ? -decimal : decimal;
}

// Returns nothing for other sentence types and for damaged ones.
inline std::optional<GpsReport> parse_nmea(std::string line) {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
    if (line.empty() || line[0] != '$') return {};

    if (const size_t star = line.find('*'); star != std::string::npos) {
        if (star + 3 != line.size() || !std::isxdigit(static_cast<unsigned char>(line[star + 1])) ||
            !std::isxdigit(static_cast<unsigned char>(line[star + 2]))) return {};
        uint8_t sum = 0;
        for (size_t i = 1; i < star; ++i) sum ^= static_cast<uint8_t>(line[i]);
        if (std::strtol(line.c_str() + star + 1, nullptr, 16) != sum) return {};
        line.resize(star);
    }

    std::vector<std::string> f(1);
    for (char c : line)
        if (c == ',') f.emplace_back();
        else f.back() += c;
    if (f.size() < 7) return {};

    size_t at;
    bool has_fix;
    if (f[0] == "$GPGGA" || f[0] == "$GNGGA") {
        at = 2;
        has_fix = f[6].size() == 1 && f[6][0] >= '1' && f[6][0] <= '8';
    }
    else if (f[0] == "$GPRMC" || f[0] == "$GNRMC") at = 3, has_fix = f[2] == "A";
    else return {};

    if (!has_fix) return GpsReport{};

    const auto lat = nmea_to_decimal(f[at], f[at + 1]);
    const auto lon = nmea_to_decimal(f[at + 2], f[at + 3]);
    if (!lat || !lon || std::abs(*lat) > 90 || std::abs(*lon) > 180) return {};
    return GpsReport{Location{*lat, *lon}};
}

// ---- destination ----------------------------------------------------------

inline double distance_m(Location a, Location b) {
    const double rad = 3.14159265358979323846 / 180;
    const double dlat = (b.latitude - a.latitude) * rad;
    const double dlon = (b.longitude - a.longitude) * rad;
    const double h = std::pow(std::sin(dlat / 2), 2) +
                     std::cos(a.latitude * rad) * std::cos(b.latitude * rad) *
                         std::pow(std::sin(dlon / 2), 2);
    const double bounded = std::clamp(h, 0.0, 1.0);
    return 6371000 * 2 * std::atan2(std::sqrt(bounded), std::sqrt(1 - bounded));
}

inline bool is_near_destination(Location here, const json& destination) {
    const auto lat = json_number(destination, "latitude");
    const auto lon = json_number(destination, "longitude");
    if (!lat || !lon || !std::isfinite(*lat) || !std::isfinite(*lon) ||
        std::abs(*lat) > 90 || std::abs(*lon) > 180) return false;

    double radius = cfg::ARRIVAL_RADIUS_M;
    for (const char* key : {"radius", "radiusM", "arrival_radius_m"})
        if (const auto value = json_number(destination, key)) {
            radius = *value;
            break;
        }
    return std::isfinite(radius) && radius > 0 && distance_m(here, {*lat, *lon}) <= radius;
}

inline bool is_ocr_matched(const std::string& text, const std::string& target, double confidence) {
    const std::string wanted = normalize_text(target);
    return confidence >= cfg::OCR_MATCH_CONFIDENCE && !wanted.empty() &&
           normalize_text(text).find(wanted) != std::string::npos;
}

// ---- navigation -----------------------------------------------------------

enum class Action {
    None, Straight, PrepareLeft, PrepareRight, Left, Right, Arrived, Reroute, Error
};

struct Instruction {
    Action action = Action::None;
    std::optional<double> distance_m;
    std::string message;
};

inline Instruction parse_instruction(const json& data) {
    static const std::vector<std::string> names = {"none",  "straight", "prepare_left",
                                                   "prepare_right", "left", "right",
                                                   "arrived", "reroute", "error"};
    const std::string name =
        data.contains("action") ? normalize_text(json_string(data, "action")) : "none";
    const auto found = std::find(names.begin(), names.end(), name);

    Instruction in;
    in.distance_m = json_number(data, "distanceMeters");
    if (in.distance_m && (!std::isfinite(*in.distance_m) || *in.distance_m < 0)) {
        in.action = Action::Error;
        in.message = "invalid navigation distance";
        return in;
    }
    if (found == names.end()) {
        in.action = Action::Error;
        in.message = "unknown navigation action: " + name;
        return in;
    }
    in.action = static_cast<Action>(found - names.begin());
    in.message = json_string(data, "message");

    const bool turn = in.action == Action::Left || in.action == Action::Right;
    if (turn && in.distance_m && *in.distance_m > cfg::TURN_NOW_M) {
        if (*in.distance_m > cfg::TURN_PREPARE_M) in.action = Action::Straight;
        else in.action = in.action == Action::Left ? Action::PrepareLeft : Action::PrepareRight;
    }
    return in;
}

inline json response_data(const json& response) {
    return response.is_object() && response.contains("data") ? response["data"] : response;
}

inline std::optional<Instruction> find_instruction(const json& response) {
    const json data = response_data(response);
    for (const json& candidate :
         {data, data.is_object() && data.contains("instruction") ? data["instruction"] : json(),
          response})
        if (candidate.is_object() && candidate.contains("action"))
            return parse_instruction(candidate);
    return {};
}

inline std::optional<json> first_destination(const json& response) {
    for (json list : {response_data(response), response}) {
        if (list.is_object()) list = list.contains("destinations") ? list["destinations"] : json();
        if (list.is_array() && !list.empty() && list[0].is_object()) return list[0];
    }
    return {};
}

// Only the explicitly selected destination may be used for arrival recognition.
inline std::optional<json> selected_destination(const json& response, const std::string& id) {
    if (id.empty()) return {};
    json list = response_data(response);
    if (list.is_object() && list.contains("destinations")) list = list["destinations"];
    if (!list.is_array()) return {};
    for (const auto& d : list)
        if (d.is_object() && json_string(d, "destinationId") == id)
            return std::optional<json>(std::in_place, d);
    return {};
}

inline Instruction mock_instruction(double elapsed) {
    static const std::vector<Instruction> steps = {
        {Action::Straight, 30, "직진"},
        {Action::PrepareLeft, 15, "15m 후 좌회전"},
        {Action::Left, 3, "좌회전"},
        {Action::PrepareRight, 15, "15m 후 우회전"},
        {Action::Right, 3, "우회전"},
    };
    return steps[static_cast<size_t>(elapsed / cfg::MOCK_NAVIGATION_STEP) % steps.size()];
}
