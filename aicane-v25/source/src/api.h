// Backend client. Every call returns nothing on failure and never throws,
// and may be used from several threads at once.
#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include <curl/curl.h>

#include "config.h"
#include "logic.h"
#include "util.h"

class Api {
public:
    std::atomic<bool> network_ok{false};

    Api() {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
            throw std::runtime_error("curl global init failed");
    }
    ~Api() { curl_global_cleanup(); }
    Api(const Api&) = delete;

    std::optional<json> destinations() {
        return request("GET", std::string("/api/destinations?userId=") + component(cfg::USER_ID));
    }

    std::optional<json> navigation() {
        return request("GET", std::string("/api/navigation/sessions/") +
                                  component(cfg::NAVIGATION_SESSION_ID) + "/instruction");
    }

    std::optional<json> save_location(Location at) {
        return request("POST", "/api/location",
                       {{"userId", cfg::USER_ID},
                        {"deviceId", cfg::DEVICE_ID},
                        {"latitude", at.latitude},
                        {"longitude", at.longitude},
                        {"timestamp", iso_now()}});
    }

    std::optional<json> save_status(bool lidar, bool camera, bool gps) {
        // The supplied backend requires battery. Never invent a percentage.
        std::ifstream gauge(cfg::BATTERY_FILE);
        std::string raw;
        if (!gauge || !std::getline(gauge, raw)) {
            LOG_WARN("status not sent: battery gauge unreadable"); return {};
        }
        const auto battery = to_double(raw);
        if (!battery || *battery < 0 || *battery > 100 || std::floor(*battery) != *battery) {
            LOG_WARN("status not sent: invalid battery measurement"); return {};
        }
        if (*battery == 0) {
            LOG_WARN("status not sent: supplied backend incorrectly rejects battery=0; server fix required"); return {};
        }
        json body = {{"deviceId", cfg::DEVICE_ID}, {"lidarOk", lidar}, {"cameraOk", camera},
                     {"gpsOk", gps}, {"networkOk", network_ok.load()}, {"battery", static_cast<int>(*battery)}};
        return request("POST", "/api/device/status", body);
    }

    std::optional<json> save_ocr(const std::string& destination_id, const std::string& text,
                                 const std::string& target, double confidence, bool matched) {
        return request("POST", "/api/ocr/results",
                       {{"destinationId", destination_id},
                        {"recognizedText", text},
                        {"targetText", target},
                        {"confidence", confidence},
                        {"matched", matched}});
    }

    std::optional<json> send_sos(std::optional<Location> at) {
        if (!at) { LOG_WARN("SOS not sent: server requires a real GPS fix"); return {}; }
        return request("POST", "/api/sos",
                       {{"eventType", "fall_detected"},
                        {"latitude", at ? json(at->latitude) : json()},
                        {"longitude", at ? json(at->longitude) : json()},
                        {"timestamp", iso_now()}});
    }

private:
    static std::string component(const std::string& text) {
        static constexpr char hex[] = "0123456789ABCDEF";
        std::string encoded;
        for (const unsigned char c : text) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
                encoded += static_cast<char>(c);
            else { encoded += '%'; encoded += hex[c >> 4]; encoded += hex[c & 15]; }
        }
        return encoded;
    }
    static size_t append(char* data, size_t size, size_t count, void* out) {
        if (count && size > SIZE_MAX / count) return 0;
        if (size * count > 1024 * 1024 - static_cast<std::string*>(out)->size()) return 0;
        try { static_cast<std::string*>(out)->append(data, size * count); }
        catch (...) { return 0; }
        return size * count;
    }

    std::optional<json> request(const std::string& method, const std::string& path,
                                const json& body = nullptr) {
        if (cfg::SERVER_BASE_URL.empty()) return {};
        if (method == "POST" && cfg::DEVICE_ID.empty()) return {};
        if (path == "/api/sos" && cfg::DEVICE_API_KEY.empty()) {
            LOG_WARN("SOS disabled: AICANE_DEVICE_KEY missing");
            return {};
        }
        std::string error;
        std::optional<json> result;
        try {
            result = send(method, path, body, error);
        } catch (const std::exception& e) {
            error = e.what();
        }
        network_ok = result.has_value();
        if (!result) LOG_WARN("%s %s failed: %s", method.c_str(), path.c_str(), error.c_str());
        return result;
    }

    static std::optional<json> send(const std::string& method, const std::string& path,
                                    const json& body, std::string& error) {
        std::unique_ptr<CURL, void (*)(CURL*)> curl(curl_easy_init(), curl_easy_cleanup);
        if (!curl) {
            error = "curl init";
            return {};
        }

        const std::string url = cfg::SERVER_BASE_URL + path;
        const std::string payload =
            body.is_null() ? "" : body.dump(-1, ' ', false, json::error_handler_t::replace);
        std::string text;
        curl_slist* list = nullptr;

        curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, cfg::API_TIMEOUT_MS);
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 1500L);
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);  // required with threads
        // Never forward a device credential through an HTTP redirect.
        curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, append);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &text);
        if (method == "POST") {
            list = curl_slist_append(list, "Content-Type: application/json");
            curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload.c_str());
            if (path == "/api/sos" && !cfg::DEVICE_API_KEY.empty())
                list = curl_slist_append(
                    list, (std::string("X-Device-Key: ") + cfg::DEVICE_API_KEY).c_str());
        }
        std::unique_ptr<curl_slist, void (*)(curl_slist*)> headers(list, curl_slist_free_all);
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());

        if (const CURLcode code = curl_easy_perform(curl.get()); code != CURLE_OK) {
            error = curl_easy_strerror(code);
            return {};
        }

        long status = 0;
        curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
        if (status < 200 || status >= 300) {
            error = "http " + std::to_string(status) + ": " + text.substr(0, 200);
            return {};
        }

        json response = json::parse(text, nullptr, false);
        const bool ok =
            response.is_array() ||
            (response.is_object() && json_string(response, "status") != "ERROR" &&
             (!response.contains("errorCode") || response["errorCode"].is_null() ||
              response["errorCode"] == "" || response["errorCode"] == 0));
        if (!ok) {
            error = "bad response: " + text.substr(0, 200);
            return {};
        }
        return response;
    }
};
