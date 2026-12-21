// Runtime settings loaded before devices and worker threads start.
#pragma once
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <nlohmann/json.hpp>

namespace cfg {
inline std::string USER_ID, DEVICE_ID, DEVICE_API_KEY, NAVIGATION_SESSION_ID, DESTINATION_ID, SERVER_BASE_URL;
inline long API_TIMEOUT_MS = 3000;
inline int I2C_BUS = 1, IMU_ADDRESS = 0x68, LIDAR_ADDRESS = 0x10;
inline int LIDAR_MIN_STRENGTH = 100, LIDAR_OFFSET_CM = 0;
inline std::string GPS_PORT = "/dev/serial0", GPIO_CHIP = "/dev/gpiochip0";
inline std::string BATTERY_FILE;
inline int GPS_BAUD = 9600, VIBRATION_GPIO = 17, VIBRATION_RIGHT_GPIO = -1;
inline bool VIBRATION_ACTIVE_LOW = false;
inline bool ENABLE_LIDAR = true, ENABLE_IMU = true, ENABLE_GPS = true;
inline bool ENABLE_CAMERA = true, ENABLE_VIBRATION = true, AUTO_SOS = false;
inline std::string CAMERA_DEVICE = "/dev/video0", CAMERA_FORMAT = "auto";
inline int CAMERA_WIDTH = 640, CAMERA_HEIGHT = 480, CAMERA_FPS = 10;
inline int CAMERA_EXPOSURE_MODE = -1, CAMERA_EXPOSURE = -1, CAMERA_GAIN = -1;
inline int CAMERA_DISCARD_FRAMES = 3, CAMERA_TIMEOUT_MS = 1000;
inline int OCR_THREADS = 1, OCR_DET_LIMIT = 640;
inline int NAVIGATION_SOURCE_MAX_AGE = 30;
inline bool LOCAL_OCR = false;
inline bool MOCK_NAVIGATION = false;
constexpr double LOOP_INTERVAL = 0.02, SENSOR_INTERVAL = 0.05, LOG_INTERVAL = 1.0;
constexpr double LOCATION_UPLOAD_INTERVAL = 5.0, STATUS_UPLOAD_INTERVAL = 10.0;
constexpr double DESTINATION_POLL_INTERVAL = 15.0, NAVIGATION_POLL_INTERVAL = 2.0;
constexpr double NAVIGATION_MAX_AGE = 5.0, OCR_CHECK_INTERVAL = 3.0;
constexpr double SOS_COOLDOWN = 30.0, GPS_STALE = 3.0;
constexpr int DANGER_CM = 50, WARNING_CM = 100, NOTICE_CM = 150;
constexpr double FREE_FALL_G = 0.45, IMPACT_G = 2.2, TILT_DEG = 65.0;
constexpr double FALL_HOLD = 1.0, FALL_IMPACT_WINDOW = 1.0, FALL_SETTLE_WINDOW = 3.0;
constexpr double TURN_PREPARE_M = 20, TURN_NOW_M = 5, ARRIVAL_RADIUS_M = 30;
constexpr float OCR_MIN_CONFIDENCE = 0.5f;
constexpr double OCR_MATCH_CONFIDENCE = 0.6;
constexpr int OCR_RETRY_COUNT = 5, OCR_MATCH_REQUIRED = 2;
constexpr double MOCK_NAVIGATION_STEP = 8.0;

inline void load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open config: " + path);
    const auto j = nlohmann::json::parse(file);
    if (!j.is_object()) throw std::runtime_error("config must be an object");
    const auto assign = [&](const char* key, auto& value) {
        if (!j.contains(key)) return;
        using T = std::decay_t<decltype(value)>;
        const auto& item = j.at(key);
        if constexpr (std::is_same_v<T, bool>) {
            if (!item.is_boolean()) throw std::runtime_error(std::string(key) + " must be boolean");
        } else if constexpr (std::is_integral_v<T>) {
            if (!item.is_number_integer() || item.get<double>() < std::numeric_limits<T>::lowest() ||
                item.get<double>() > std::numeric_limits<T>::max())
                throw std::runtime_error(std::string(key) + " must be an in-range integer");
        } else if (!item.is_string()) throw std::runtime_error(std::string(key) + " must be a string");
        value = item.get<T>();
    };
    const std::string allowed =
        " user_id device_id navigation_session_id destination_id server_base_url battery_file "
        "i2c_bus imu_address lidar_address lidar_offset_cm gps_port gps_baud "
        "gpio_chip vibration_gpio vibration_right_gpio vibration_active_low enable_lidar enable_imu enable_gps "
        "enable_camera enable_vibration auto_sos camera_device camera_width camera_height "
        "camera_fps camera_format camera_exposure_mode camera_exposure camera_gain "
        "camera_discard_frames camera_timeout_ms local_ocr ocr_threads ocr_det_limit mock_navigation navigation_max_age_s ";
    for (const auto& item : j.items())
        if (allowed.find(" " + item.key() + " ") == std::string::npos)
            throw std::runtime_error("unknown config key: " + item.key());
    assign("user_id", USER_ID); assign("device_id", DEVICE_ID);
    assign("navigation_session_id", NAVIGATION_SESSION_ID); assign("destination_id", DESTINATION_ID);
    assign("server_base_url", SERVER_BASE_URL); assign("i2c_bus", I2C_BUS);
    assign("battery_file", BATTERY_FILE);
    assign("imu_address", IMU_ADDRESS); assign("lidar_address", LIDAR_ADDRESS);
    assign("lidar_offset_cm", LIDAR_OFFSET_CM); assign("gps_port", GPS_PORT); assign("gps_baud", GPS_BAUD);
    assign("gpio_chip", GPIO_CHIP); assign("vibration_gpio", VIBRATION_GPIO);
    VIBRATION_RIGHT_GPIO = -1; // old configs explicitly stay single-output
    assign("vibration_right_gpio", VIBRATION_RIGHT_GPIO);
    if (VIBRATION_RIGHT_GPIO < -1 || VIBRATION_RIGHT_GPIO > 10000 ||
        VIBRATION_RIGHT_GPIO == VIBRATION_GPIO)
        throw std::runtime_error("invalid or duplicate vibration_right_gpio");
    assign("vibration_active_low", VIBRATION_ACTIVE_LOW);
    assign("enable_lidar", ENABLE_LIDAR); assign("enable_imu", ENABLE_IMU);
    assign("enable_gps", ENABLE_GPS); assign("enable_camera", ENABLE_CAMERA);
    assign("enable_vibration", ENABLE_VIBRATION); assign("auto_sos", AUTO_SOS);
    assign("camera_device", CAMERA_DEVICE); assign("camera_width", CAMERA_WIDTH);
    assign("camera_height", CAMERA_HEIGHT); assign("camera_fps", CAMERA_FPS);
    assign("camera_format", CAMERA_FORMAT); assign("camera_exposure_mode", CAMERA_EXPOSURE_MODE);
    assign("camera_exposure", CAMERA_EXPOSURE); assign("camera_gain", CAMERA_GAIN);
    assign("camera_discard_frames", CAMERA_DISCARD_FRAMES); assign("camera_timeout_ms", CAMERA_TIMEOUT_MS);
    assign("local_ocr", LOCAL_OCR); assign("ocr_threads", OCR_THREADS); assign("ocr_det_limit", OCR_DET_LIMIT);
    assign("navigation_max_age_s", NAVIGATION_SOURCE_MAX_AGE);
    assign("mock_navigation", MOCK_NAVIGATION);
    while (!SERVER_BASE_URL.empty() && SERVER_BASE_URL.back() == '/') SERVER_BASE_URL.pop_back();
    if (!SERVER_BASE_URL.empty() && SERVER_BASE_URL.rfind("https://", 0) != 0)
        throw std::runtime_error("server_base_url must use HTTPS");
    if (I2C_BUS < 0 || IMU_ADDRESS < 8 || IMU_ADDRESS > 0x77 || LIDAR_ADDRESS < 8 ||
        LIDAR_ADDRESS > 0x77 || IMU_ADDRESS == LIDAR_ADDRESS || VIBRATION_GPIO < 0 ||
        VIBRATION_GPIO > 10000 || CAMERA_WIDTH < 16 || CAMERA_WIDTH > 4096 ||
        CAMERA_HEIGHT < 16 || CAMERA_HEIGHT > 4096 || CAMERA_FPS < 1 || CAMERA_FPS > 60 ||
        CAMERA_DISCARD_FRAMES < 0 || CAMERA_DISCARD_FRAMES > 30 ||
        CAMERA_TIMEOUT_MS < 100 || CAMERA_TIMEOUT_MS > 10000 ||
        OCR_THREADS < 1 || OCR_THREADS > 4 || OCR_DET_LIMIT < 32 || OCR_DET_LIMIT > 1280 ||
        NAVIGATION_SOURCE_MAX_AGE < 1 || NAVIGATION_SOURCE_MAX_AGE > 120 ||
        LIDAR_OFFSET_CM < -100 || LIDAR_OFFSET_CM > 100 || CAMERA_EXPOSURE_MODE < -1 || CAMERA_EXPOSURE_MODE > 3 ||
        CAMERA_EXPOSURE < -1 || CAMERA_GAIN < -1)
        throw std::runtime_error("config value outside supported range");
    if (CAMERA_FORMAT != "auto" && CAMERA_FORMAT != "MJPEG" && CAMERA_FORMAT != "YUYV")
        throw std::runtime_error("camera_format must be auto, MJPEG or YUYV");
    if (GPS_BAUD != 9600 && GPS_BAUD != 38400 && GPS_BAUD != 115200)
        throw std::runtime_error("gps_baud must be 9600, 38400 or 115200");
    if (MOCK_NAVIGATION) throw std::runtime_error("mock navigation is restricted to selftest");
    DEVICE_API_KEY.clear();
    if (const char* key = std::getenv("AICANE_DEVICE_KEY")) DEVICE_API_KEY = key;
    if (DEVICE_API_KEY.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("device key must not contain line breaks");
    for (const auto* id : {&USER_ID, &DEVICE_ID, &NAVIGATION_SESSION_ID, &DESTINATION_ID})
        if (id->find_first_of("{}") != std::string::npos)
            throw std::runtime_error("replace ID templates with actual server IDs");
    if (AUTO_SOS && (DEVICE_API_KEY.empty() || SERVER_BASE_URL.empty() || DEVICE_ID.empty()))
        throw std::runtime_error("auto_sos needs HTTPS server, device_id and AICANE_DEVICE_KEY");
}
} // namespace cfg
