// Real device tests. Ctrl+C stops loops and releases the motor line.
#include <atomic>
#include <csignal>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include "api.h"
#include "ocr.h"
#include "sensors.h"
#include "vibration.h"

namespace {
std::atomic<bool> stopping{false};
static_assert(std::atomic<bool>::is_always_lock_free);
void wait_motor(Vibration& motor) {
    while (!stopping && motor.busy()) { motor.tick(); sleep_sec(0.02); }
    motor.off();
}
int positive_count(const std::string& text) {
    size_t used = 0;
    const long value = std::stol(text, &used);
    if (used != text.size() || value < 1 || value > 1000)
        throw std::runtime_error("count must be an integer from 1 to 1000");
    return static_cast<int>(value);
}
void help() {
    std::puts("usage: hwtest [--config FILE] lidar | imu [--vibrate] | gps | vibration [left|right|both|check]\n"
              "       hwtest [--config FILE] camera [output.jpg]\n"
              "       hwtest [--config FILE] ocr [count]\n"
              "       hwtest [--config FILE] sos --send  (REAL server event; requires GPS fix)");
}
}
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    for (const int signal : {SIGINT, SIGTERM})
        std::signal(signal, [](int) { stopping = true; });
    try {
        std::vector<std::string> args(argv + 1, argv + argc);
        std::string config = (std::filesystem::read_symlink("/proc/self/exe").parent_path() / "config.json").string();
        if (args.size() >= 2 && args[0] == "--config") {
            config = args[1]; args.erase(args.begin(), args.begin() + 2);
        }
        if (args.empty() || args[0] == "--help") { help(); return args.empty() ? 2 : 0; }
        const std::string name = args[0];
        const bool valid =
            ((name == "lidar" || name == "gps" ) && args.size() == 1) ||
            (name == "vibration" && (args.size() == 1 || (args.size()==2 &&
                (args[1]=="left" || args[1]=="right" || args[1]=="both" || args[1]=="check")))) ||
            (name == "imu" && (args.size() == 1 || (args.size() == 2 && args[1] == "--vibrate"))) ||
            ((name == "camera" || name == "ocr") && args.size() <= 2) ||
            (name == "sos" && args.size() == 2 && args[1] == "--send");
        if (!valid) { help(); return 2; }
        cfg::load(config);
        if (name == "lidar") {
            Lidar lidar;
            while (!stopping) {
                try {
                    const auto f = lidar.read();
                    std::printf("distance=%dcm strength=%d valid=%d risk=%s\n",
                                f.distance_cm, f.strength, f.valid(),
                                to_string(classify_distance(f.valid() ? f.distance_cm : 0)));
                } catch (const std::exception& e) { LOG_WARN("%s", e.what()); }
                sleep_sec(0.1);
            }
        } else if (name == "imu") {
            Imu imu;
            FallDetector detector;
            const auto motor = args.size() == 2 ? std::make_unique<Vibration>() : nullptr;
            while (!stopping) {
                const auto s = imu.read();
                const auto fall = detector.update(s, monotonic_now());
                std::printf("accel=(%.2f %.2f %.2f) %.2fg gyro=(%.1f %.1f %.1f) pitch=%.1f roll=%.1f temp=%.1fC state=%s\n",
                            s.ax, s.ay, s.az, s.magnitude(), s.gx, s.gy, s.gz,
                            s.pitch(), s.roll(), s.temp, to_string(fall));
                if (motor) {
                    if (fall == Fall::Detected) motor->play(Pattern::Error);
                    motor->tick();
                }
                sleep_sec(0.02);
            }
        } else if (name == "gps") {
            Gps gps;
            while (!stopping) {
                const auto at = gps.read();
                if (at) std::printf("fix %.6f, %.6f\n", at->latitude, at->longitude);
                else std::puts(gps.state());
                sleep_sec(0.2);
            }
        } else if (name == "vibration") {
            if (!cfg::ENABLE_VIBRATION) throw std::runtime_error("vibration disabled");
            if (args.size()==2 && cfg::VIBRATION_RIGHT_GPIO < 0)
                throw std::runtime_error("dual test requires vibration_right_gpio");
            Vibration motor;
            if (args.size()==2) {
                for (const auto p : {Pattern::Left, Pattern::Right, Pattern::Straight}) {
                    const std::string side = motor_side(p,true);
                    if (stopping) break;
                    if (args[1]!="check" && args[1]!=side) continue;
                    std::printf("TEST %s\n",side.c_str());
                    motor.play(p);
                    wait_motor(motor);
                    if (!stopping) sleep_sec(1);
                }
                std::puts("outputs OFF");
                return 0;
            }
            const std::vector<std::pair<const char*, Pattern>> patterns = {
                {"straight", Pattern::Straight}, {"prepare-left", Pattern::PrepareLeft},
                {"left", Pattern::Left}, {"prepare-right", Pattern::PrepareRight},
                {"right", Pattern::Right}, {"obstacle", Pattern::Obstacle},
                {"notice",Pattern::Notice}, {"danger",Pattern::Danger}, {"boot",Pattern::Boot},
                {"connected",Pattern::Connected}, {"lost",Pattern::Lost}, {"accessory",Pattern::AccessoryFault},
                {"battery",Pattern::BatteryLow}, {"sign",Pattern::OcrSearching}, {"impact",Pattern::Error},
                {"sensor-fault", Pattern::SensorFault}, {"arrived", Pattern::Arrived}};
            for (const auto& [label, pattern] : patterns) {
                if (stopping) break;
                std::puts(label); motor.play(pattern); wait_motor(motor); sleep_sec(0.5);
            }
        } else if (name == "camera" || name == "ocr") {
            const int count = name == "ocr" && args.size() == 2 ? positive_count(args[1]) : 0;
            Camera camera; camera.set_stop_flag(&stopping);
            if (name == "camera") {
                const auto frame = camera.read_fresh();
                if (stopping) return 0;
                if (frame.empty()) throw std::runtime_error("camera opened but no usable frame");
                const auto output = args.size() == 2 ? args[1] : "camera-test.jpg";
                if (!jpeg_frame::save(output, frame)) throw std::runtime_error("cannot write JPEG: " + output);
                const auto mean = cv::mean(frame);
                std::printf("saved %s (%dx%d), mean BGR=%.1f %.1f %.1f; inspect image before OCR\n",
                            output.c_str(), frame.cols, frame.rows, mean[0], mean[1], mean[2]);
            } else {
                Ocr ocr;
                for (int i = 0; !stopping && (count == 0 || i < count); ++i) {
                    const auto frame = camera.read_fresh();
                    if (stopping) break;
                    if (frame.empty()) throw std::runtime_error("no usable camera frame");
                    const double before = monotonic_now();
                    const auto result = ocr.recognize(frame);
                    std::printf("[%.2fs] %.2f %s\n", monotonic_now() - before, result.confidence, result.text.c_str());
                    for (const auto& line : result.lines) std::printf("  %.2f %s\n", line.confidence, line.text.c_str());
                    sleep_sec(0.2);
                }
            }
        } else if (name == "sos") {
            if (cfg::SERVER_BASE_URL.empty() || cfg::DEVICE_ID.empty() || cfg::DEVICE_API_KEY.empty())
                throw std::runtime_error("SOS needs HTTPS server, device_id and AICANE_DEVICE_KEY");
            Gps gps;
            std::optional<Location> at;
            const double until = monotonic_now() + 30;
            while (!stopping && !at && monotonic_now() < until) { at = gps.read(); sleep_sec(0.2); }
            if (stopping) return 0;
            if (!at) throw std::runtime_error("no GPS fix within 30 seconds; no SOS sent");
            Api api;
            if (!api.send_sos(at)) throw std::runtime_error("SOS request failed");
            std::puts("REAL SOS accepted by server");
        }
        return 0;
    } catch (const std::exception& e) {
        if (stopping) return 0;
        std::fprintf(stderr, "hwtest: %s\n", e.what());
        return 1;
    }
}
