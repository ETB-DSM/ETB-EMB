// Pi 3 runtime: only the main thread owns the motor. Device reads,
// network and OCR have independent jobs. Sensor age gates all navigation.
#include <atomic>
#include <string_view>
#include <csignal>
#include <filesystem>
#include <memory>
#include <optional>
#include "reader.h"
#include "api.h"
#include "job.h"
#include "navigation_age.h"
#include "ocr.h"
#include "sensors.h"
#include "vibration.h"
#include "ble.h"

namespace {
std::atomic<bool> stop_requested{false};
static_assert(std::atomic<bool>::is_always_lock_free);

template <class T>
std::unique_ptr<T> start(const char* name, bool enabled) {
    if (!enabled) { LOG_INFO("%s disabled", name); return nullptr; }
    try {
        auto device = std::make_unique<T>();
        LOG_INFO("%s opened; measurements still need validation", name);
        return device;
    } catch (const std::exception& e) {
        LOG_ERROR("%s unavailable: %s", name, e.what());
        return nullptr;
    }
}
struct GpsUpdate { std::optional<Location> fix; double at; const char* state; };
std::optional<Pattern> pattern_for(Action action) {
    switch (action) {
        case Action::Straight: return Pattern::Straight;
        case Action::PrepareLeft: return Pattern::PrepareLeft;
        case Action::PrepareRight: return Pattern::PrepareRight;
        case Action::Left: return Pattern::Left;
        case Action::Right: return Pattern::Right;
        case Action::Arrived: return Pattern::Arrived;
        case Action::Error: case Action::Reroute: return Pattern::Error;
        case Action::None: return {};
    }
    return {};
}
struct Sample {
    std::optional<LidarFrame> lidar;
    std::optional<ImuSample> imu;
    std::optional<Location> location;
    double lidar_at = 0, imu_at = 0, gps_at = 0;
};
struct NavReply { Instruction instruction; double requested_at; };
struct OcrReply { bool matched; std::string destination; std::string text{}; double confidence=0; double captured=0; std::string scan{}; bool failed=false; };

OcrReply check_sign(Camera& camera, std::unique_ptr<Ocr>& ocr, Api& api, const json& destination) {
    const std::string identity = destination.dump();
    if (!ocr) ocr = std::make_unique<Ocr>();
    const std::string target = json_string(destination, "targetText");
    std::optional<OcrResult> last;
    int matches = 0;
    for (int i = 0; i < cfg::OCR_RETRY_COUNT && !stop_requested; ++i) {
        const cv::Mat frame = camera.read_fresh();
        if (frame.empty()) { matches = 0; continue; }
        last = ocr->recognize(frame);
        LOG_INFO("OCR text=%s confidence=%.2f", last->text.c_str(), last->confidence);
        // Consecutive frames must each contain the target on a confident text line.
        bool found = false;
        for (const auto& line : last->lines)
            if (is_ocr_matched(line.text, target, line.confidence)) found = true;
        matches = found ? matches + 1 : 0;
        if (matches >= cfg::OCR_MATCH_REQUIRED) break;
    }
    const bool matched = matches >= cfg::OCR_MATCH_REQUIRED;
    if (last && !last->text.empty() && last->confidence > 0 && last->confidence <= 1 && !stop_requested)
        api.save_ocr(json_string(destination, "destinationId"), last->text, target, last->confidence, matched);
    return {matched, identity};
}

void run(int channel) {
    const bool ble_mode = channel >= 0;
    ble::Link link(channel);
    if (ble_mode) LOG_INFO("BLE mode: phone handles navigation and SOS delivery; impact detection local");
    Api api;
    auto vibration = start<Vibration>("motor", cfg::ENABLE_VIBRATION);
    using Range = std::pair<LidarFrame, double>;
    using Motion = std::pair<ImuSample, double>;
    Reader<Lidar, Range> lidar(cfg::ENABLE_LIDAR, "LiDAR", cfg::SENSOR_INTERVAL,
        [](Lidar& d){ auto x=d.read(); return Range{x, monotonic_now()}; });
    Reader<Imu, Motion> imu(cfg::ENABLE_IMU, "IMU", 0.025,
        [](Imu& d){ auto x=d.read(); return Motion{x, monotonic_now()}; });
    Reader<Gps, GpsUpdate> gps(cfg::ENABLE_GPS, "GPS", 0.1,
        [](Gps& d){ auto x=d.read(); return GpsUpdate{x, d.report_time(), d.state()}; });
    const char* gps_state = "waiting";
    double gps_seen = -1e9, motor_retry = monotonic_now() + 5;
    std::unique_ptr<Camera> camera;
    std::atomic<double> frame_at{-1e9};
    std::unique_ptr<Ocr> ocr;
    FallDetector fall_detector;
    Sample sample;
    std::optional<json> destination;
    bool arrived = false;
    std::optional<double> pending_sos_at;
    std::optional<Location> pending_sos_location;
    int sos_attempts = 0;
    double last_sos_event = -1e9, last_log = -1e9, last_fault_warning = -1e9;
    std::string last_scan;
    double next_camera_probe = 0;
    last_fault_warning = monotonic_now() - 9;
    double impact_at = -1e9;
    Risk previous_risk = Risk::Unknown;
    bool risk_initialized = false;
    RangeFilter ranges;
    FaultLatch imu_fault, gps_fault, camera_fault;
    bool camera_failed=false;
    std::optional<Pattern> feedback;
    double until=0;
    const bool network_enabled = !ble_mode && !cfg::SERVER_BASE_URL.empty() && !cfg::DEVICE_ID.empty();
    const bool nav_enabled = network_enabled && !cfg::NAVIGATION_SESSION_ID.empty();
    const bool status_enabled = network_enabled && !cfg::BATTERY_FILE.empty();
    const bool destination_enabled = network_enabled && !cfg::USER_ID.empty() && !cfg::DESTINATION_ID.empty();
    LOG_INFO("network=%s navigation=%s OCR-arrival=%s auto-SOS=%s",
             network_enabled ? "configured" : "disabled", nav_enabled ? "configured" : "disabled",
             destination_enabled ? "configured" : "disabled", cfg::AUTO_SOS ? "enabled" : "disabled");
    LOG_WARN("fall events describe cane motion; user-fall detection is not validated");
    if (network_enabled && !status_enabled)
        LOG_WARN("status upload disabled: backend requires battery; configure a real gauge file or update server schema");

    // Destroy futures before the devices they reference.
    LOG_INFO("local OCR=%s", cfg::LOCAL_OCR && cfg::ENABLE_CAMERA ? "on-demand (paired BLE)" : "off");
    Job<std::optional<json>> destination_job;
    Job<NavReply> navigation_job;
    Job<OcrReply> ocr_job;
    Job<bool> sos_job, location_job, status_job;

    const auto vibrate = [&](Pattern pattern) {
        if (vibration) {
            try { vibration->play(pattern); }
            catch (const std::exception& e) { LOG_ERROR("motor disabled: %s", e.what()); vibration.reset(); }
        }
    };
    while (!stop_requested) {
        const double loop_started = monotonic_now();
        bool new_fall_event = false;
        if (vibration) {
            try { vibration->tick(); }
            catch (const std::exception& e) { LOG_ERROR("motor disabled: %s", e.what()); vibration.reset(); }
        }
        if (!vibration && cfg::ENABLE_VIBRATION && loop_started >= motor_retry) {
            vibration = start<Vibration>("motor", true);
            motor_retry = loop_started + 5;
        }
        if (const auto range = lidar.take()) {
            sample.lidar = range->first;
            sample.lidar_at = range->second;
        }
        if (const auto update = gps.take()) {
            sample.location = update->fix;
            sample.gps_at = update->at;
            gps_state = update->state;
            gps_seen = loop_started;
        }
        if (const auto fresh = imu.take()) {
            sample.imu = fresh->first;
            sample.imu_at = fresh->second;
            if (sample.imu && monotonic_now() - sample.imu_at <= 0.5) {
                const auto fall = fall_detector.update(*sample.imu, sample.imu_at);
                if (fall == Fall::Detected) {
                    LOG_WARN("cane drop/impact/tilt sequence detected");
                    new_fall_event = true;
                    if (cfg::AUTO_SOS && monotonic_now() - last_sos_event >= cfg::SOS_COOLDOWN) {
                        last_sos_event = monotonic_now();
                        pending_sos_at = last_sos_event;
                        pending_sos_location = sample.location;
                        sos_attempts = 0;
                    }
                }
            } else fall_detector.reset();
        }
        const double now = monotonic_now();
        const bool lidar_ok = sample.lidar && sample.lidar->valid() && now - sample.lidar_at <= 0.5;
        const bool gps_ok = sample.location && now - sample.gps_at <= cfg::GPS_STALE;
        const Risk risk = ranges.update(lidar_ok ? std::optional<int>(sample.lidar->distance_cm) : std::nullopt, sample.lidar_at);
        if (risk != previous_risk || !risk_initialized) {
            if (vibration) {
                try { vibration->off(); }
                catch (const std::exception& e) { LOG_ERROR("motor off failed: %s", e.what()); vibration.reset(); }
            }
            previous_risk = risk;
            risk_initialized = true;
        }
        if (risk == Risk::Unknown) {
            if (vibration) {
                try { vibration->cancel_navigation(); }
                catch (const std::exception& e) { LOG_ERROR("motor disabled: %s", e.what()); vibration.reset(); }
            }
            if (cfg::ENABLE_LIDAR && now - last_fault_warning >= 10.0) {
                LOG_WARN("no valid recent LiDAR sample; direction guidance suppressed");
                vibrate(Pattern::SensorFault);
                last_fault_warning = now;
            }
        } else if (risk == Risk::Danger) vibrate(Pattern::Danger);
        else if (risk == Risk::Warning) vibrate(Pattern::Obstacle);
        else if (risk == Risk::Notice) vibrate(Pattern::Notice);
        if (new_fall_event) {
            impact_at = link.clock_now();
            vibrate(Pattern::Error);
            // The next five status reports repeat this timestamp if the datagram is lost.
            if (ble_mode) {
                const json event = {{"impactAt",impact_at}};
                link.reply(("I:"+event.dump()).c_str());
            }
        }

        if (ble_mode) {
            const bool cancel = link.poll();
            if (link.gate.signal) {
                feedback=link.gate.signal;
                until=now+2;
                link.gate.signal.reset();
            }
            if (cancel && vibration) {
                try { vibration->cancel_navigation(); }
                catch (const std::exception& e) { LOG_ERROR("motor disabled: %s", e.what()); vibration.reset(); }
            }
            if (!link.gate.scanning(link.clock_now())) link.gate.scan.clear();
            if (last_scan != link.gate.scan) {
                last_scan = link.gate.scan;
                camera_failed=false;
                next_camera_probe = 0;
                frame_at = -1e9;
                LOG_INFO("OCR window %s", last_scan.empty() ? "closed" : "open");
            }
            if (link.gate.hit) {
                link.gate.hit=false;
                feedback.reset();
                const bool allowed=lidar_ok && risk==Risk::Safe && !new_fall_event &&
                    !link.gate.pending && vibration && !vibration->blocks_direction() && link.gate.online(link.clock_now());
                if (allowed) vibrate(Pattern::Arrived);
                LOG_INFO("OCR sign candidate cue=%s", allowed && vibration ? "requested" : "suppressed");
            }
            const bool received = link.gate.pending.has_value();
            const auto cue = link.gate.take(lidar_ok && risk == Risk::Safe, link.clock_now());
            if (received) {
                feedback.reset();
                const char* result = !cue ? "BLOCKED" : !vibration ? "NO MOTOR" :
                    vibration->blocks_direction() ? "BUSY" : "PLAY";
                if (cue && vibration && !vibration->blocks_direction()) {
                    vibrate(*cue);
                    if (!vibration) result = "NO MOTOR";
                }
                LOG_INFO("BLE result=%s", result);
                link.reply(result);
            }
        }
        if (now - sample.imu_at > 0.5) fall_detector.reset();
        const bool imu_alert=imu_fault.update(cfg::ENABLE_IMU && (!sample.imu || now-sample.imu_at>.5),now,3);
        const std::string_view gps_mode(gps_state);
        const bool gps_alert=gps_fault.update(cfg::ENABLE_GPS && (now-gps_seen>1 ||
            gps_mode=="offline" || gps_mode=="no-bytes" || gps_mode=="UART/no-report"),now,10);
        const bool cam_alert=camera_fault.update(camera_failed && !last_scan.empty(),now,0);
        if (imu_alert || gps_alert || cam_alert) {
            LOG_WARN("sensor fault event imu=%d gps_uart=%d camera_ocr=%d",imu_alert,gps_alert,cam_alert);
            if (!feedback) { feedback=Pattern::AccessoryFault; until=now+2; }
        }
        if (feedback && now>=until) feedback.reset();
        if (feedback && risk==Risk::Safe && vibration && !vibration->busy()) {
            vibrate(*feedback);
            feedback.reset();
        }
        if (now - last_log >= cfg::LOG_INTERVAL) {
            const bool imu_ok = sample.imu && now - sample.imu_at <= 0.5;
            const auto range = !cfg::ENABLE_LIDAR ? std::string("off") :
                lidar_ok ? std::to_string(sample.lidar->distance_cm) + "cm" :
                sample.lidar && now - sample.lidar_at <= 0.5 ? "invalid" : "no-data";
            LOG_INFO("LiDAR=%s [%s] | IMU=%s | GPS=%s | CAM=%s | MOTOR=%s | arrived=%s",
                range.c_str(), to_string(risk),
                !cfg::ENABLE_IMU ? "off" : imu_ok ? "data" : "no-data",
                !cfg::ENABLE_GPS ? "off" : now - gps_seen > 1 ? "offline" : gps_ok ? "fix" :
                now - sample.gps_at > cfg::GPS_STALE && std::string(gps_state) == "fix" ? "stale" : gps_state,
                !cfg::ENABLE_CAMERA || !cfg::LOCAL_OCR ? "off" : last_scan.empty() ? "standby" : !camera_failed && now - frame_at.load() < 15 ? "frame" : "waiting/error",
                !cfg::ENABLE_VIBRATION ? "off" : vibration ? (vibration->busy() ? "pattern" : "ready") : "offline",
                ble_mode ? "app" : arrived ? "yes" : "no");
            if (ble_mode) {
                const char* gps_label = !cfg::ENABLE_GPS ? "off" : now-gps_seen>1 ? "offline" :
                    gps_ok ? "fix" : std::string(gps_state)=="fix" ? "stale" : gps_state;
                const json status = {{"cm",lidar_ok ? json(sample.lidar->distance_cm) : json(nullptr)},
                    {"risk",to_string(risk)}, {"imu",imu_ok}, {"gps",gps_label},
                    {"camera",!last_scan.empty() && !camera_failed && now-frame_at.load()<15},
                    {"cameraState", !cfg::ENABLE_CAMERA || !cfg::LOCAL_OCR ? "off" : last_scan.empty() ? "standby" :
                        camera_failed ? "error" : now-frame_at.load()<15 ? "frame" : "waiting"}, {"motor",bool(vibration)},
                    {"caneImpact",link.clock_now()-impact_at<5}, {"impactAt",impact_at}, {"at",link.clock_now()}};
                link.reply(("S:"+status.dump()).c_str());
            }
            last_log = now;
        }

        if (const auto response = destination_job.take()) {
            if (*response != destination) { destination = *response; arrived = false; }
        }
        if (destination_enabled)
            destination_job.run_every(cfg::DESTINATION_POLL_INTERVAL, [&]() -> std::optional<json> {
                const auto response = api.destinations();
                // A failed refresh must invalidate the previous destination.
                return response ? selected_destination(*response, cfg::DESTINATION_ID) : std::nullopt;
            });

        const auto nav = navigation_job.take(); // consume even while an obstacle suppresses output
        if (nav_enabled && !arrived)
            navigation_job.run_every(cfg::NAVIGATION_POLL_INTERVAL, [&] {
                const double requested = monotonic_now();
                const auto response = api.navigation();
                const double wall = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                const auto instruction = response ? recent_instruction(*response, wall, cfg::NAVIGATION_SOURCE_MAX_AGE) : std::nullopt;
                if (response && !instruction) LOG_WARN("navigation missing/old timestamp; guidance suppressed (check Pi clock and app updates)");
                return NavReply{instruction.value_or(Instruction{}), requested};
            });
        if (nav && !arrived && lidar_ok && risk == Risk::Safe &&
            now - nav->requested_at <= cfg::NAVIGATION_MAX_AGE) {
            LOG_INFO("navigation=%s", nav->instruction.message.c_str());
            if (const auto p = pattern_for(nav->instruction.action)) vibrate(*p);
            if (nav->instruction.action == Action::Arrived) {
                arrived = true;
                LOG_INFO("navigation arrived; obstacle sensing continues");
            }
        }
        if (const auto result = ocr_job.take()) {
            if (ble_mode && result->scan==link.gate.scan && link.gate.scanning(link.clock_now())) {
                camera_failed=result->failed;
                frame_at=camera_failed ? -1e9 : monotonic_now();
                const json event = {{"at",result->captured},{"text",result->text.substr(0,512)},
                    {"confidence",result->confidence},{"id",result->scan},{"error",result->failed},
                    {"truncated",result->text.size()>512}};
                link.reply(("O:"+event.dump(-1,' ',false,json::error_handler_t::ignore)).c_str());
            }
            if (result->matched && destination && result->destination == destination->dump() &&
                gps_ok && lidar_ok && risk == Risk::Safe && is_near_destination(*sample.location, *destination) && !arrived) {
                arrived = true;
                vibrate(Pattern::Arrived);
                LOG_INFO("destination sign matched; obstacle sensing continues");
            }
        }
        const bool verify = !arrived && destination && gps_ok && lidar_ok && risk == Risk::Safe &&
            is_near_destination(*sample.location, *destination);
        if (ble_mode && cfg::ENABLE_CAMERA && cfg::LOCAL_OCR &&
            link.gate.scanning(link.clock_now()) && now >= next_camera_probe) {
            // One fresh stream per shot. No camera buffers survive across requests.
            const auto id=link.gate.scan;
            if (ocr_job.run_every(cfg::OCR_CHECK_INTERVAL, [&, id] {
                OcrReply r{false, ""};
                r.scan=id;
                try {
                    const auto frame=[] {
                        Camera shot;
                        shot.set_stop_flag(&stop_requested);
                        return shot.read_fresh();
                    }();
                    if (frame.empty()) throw std::runtime_error("empty camera frame");
                    r.captured=link.clock_now();
                    if (!ocr) ocr = std::make_unique<Ocr>();
                    const auto result=ocr->recognize(frame);
                    r.text=result.text;
                    r.confidence=result.confidence;
                    LOG_INFO("OCR scan confidence=%.2f bytes=%zu",r.confidence,r.text.size());
                } catch (const std::exception& e) {
                    r.captured=link.clock_now();
                    r.failed=true;
                    LOG_WARN("OCR capture or inference failed: %s",e.what());
                }
                return r;
            })) next_camera_probe=now+4;
        }
        if (!ble_mode && cfg::ENABLE_CAMERA && (verify || now >= next_camera_probe)) {
            const auto target = verify ? destination : std::optional<json>{};
            if (ocr_job.run_every(cfg::OCR_CHECK_INTERVAL, [&, target] {
                try {
                    if (!camera) {
                        camera = std::make_unique<Camera>();
                        camera->set_stop_flag(&stop_requested);
                    }
                    if (target) {
                        auto result = check_sign(*camera, ocr, api, *target);
                        if (!camera->last_read_ok()) throw std::runtime_error("camera capture failed");
                        frame_at = camera->last_frame_time();
                        return result;
                    }
                    const auto frame = camera->read_fresh();
                    if (frame.empty()) throw std::runtime_error("empty frame, reopening camera");
                    const double captured = link.clock_now();
                    frame_at = monotonic_now();
                    const auto mean = cv::mean(frame);
                    const double level = (mean[0]+mean[1]+mean[2])/3;
                    if (level > 245 || level < 8) LOG_WARN("camera brightness %.0f/255: check exposure", level);
                    if (cfg::LOCAL_OCR && !stop_requested) {
                        if (!ocr) ocr = std::make_unique<Ocr>();
                        const auto result = ocr->recognize(frame);
                        if (ble_mode) {
                            LOG_INFO("local OCR confidence=%.2f bytes=%zu", result.confidence, result.text.size());
                            return OcrReply{false, "", result.text, result.confidence, captured};
                        }
                        LOG_INFO("local OCR (no arrival decision) confidence=%.2f text=%s",
                                 result.confidence, result.text.empty() ? "(none)" : result.text.c_str());
                    }
                    return OcrReply{false, ""};
                } catch (...) {
                    if (camera && !camera->last_read_ok()) { camera.reset(); frame_at = -1e9; }
                    throw;
                }
            })) {
                next_camera_probe = now + (cfg::LOCAL_OCR ? 5 : 10);
                if (verify) vibrate(Pattern::OcrSearching);
            }
        }

        if (const auto sent = sos_job.take()) {
            if (*sent) { LOG_WARN("SOS accepted"); pending_sos_at.reset(); }
        }
        if (pending_sos_at && now - *pending_sos_at > 15) {
            LOG_ERROR("SOS event expired after bounded retries"); pending_sos_at.reset();
        }
        if (pending_sos_at && !pending_sos_location && gps_ok) pending_sos_location = sample.location;
        if (pending_sos_at && pending_sos_location && sos_attempts < 3) {
            const auto at = pending_sos_location;
            if (sos_job.run_every(3.0, [&, at] { return api.send_sos(at).has_value(); })) ++sos_attempts;
        }
        location_job.take();
        status_job.take();
        if (network_enabled) {
            if (gps_ok && !cfg::USER_ID.empty()) {
                const auto at = *sample.location;
                location_job.run_every(cfg::LOCATION_UPLOAD_INTERVAL, [&, at] { return api.save_location(at).has_value(); });
            }
            const bool camera_ok = now - frame_at.load() < 15;
            if (status_enabled)
                status_job.run_every(cfg::STATUS_UPLOAD_INTERVAL, [&, lidar_ok, gps_ok, camera_ok] {
                    return api.save_status(lidar_ok, camera_ok, gps_ok).has_value();
                });
        }
        sleep_sec(cfg::LOOP_INTERVAL - (monotonic_now() - loop_started));
    }
    if (vibration) vibration->off();
}
} // namespace

int main(int argc, char** argv) {
    for (const int signal : {SIGINT, SIGTERM})
        std::signal(signal, [](int) { stop_requested = true; });
    try {
        std::string config = (std::filesystem::read_symlink("/proc/self/exe").parent_path() / "config.json").string();
        if (argc == 3 && std::string(argv[1]) == "--config") config = argv[2];
        else if (argc != 1) { std::fprintf(stderr, "usage: aicane [--config FILE]\n"); return 2; }
        cfg::load(config);
        LOG_INFO("AI-Cane Raspberry Pi V2 started");
        int channel=-1;
        if (const auto* value=std::getenv("AICANE_BLE_FD")) {
            channel=std::stoi(value);
            int kind=0; socklen_t len=sizeof kind;
            if (channel<3 || getsockopt(channel,SOL_SOCKET,SO_TYPE,&kind,&len) || kind!=SOCK_SEQPACKET)
                throw std::runtime_error("invalid BLE channel");
            cfg::AUTO_SOS=false;
        }
        if (channel < 0) throw std::runtime_error("Start with ./run.sh (BLE required)");
        run(channel);
        LOG_INFO("AI-Cane stopped");
    } catch (const std::exception& e) { LOG_ERROR("fatal: %s", e.what()); return 1; }
}
