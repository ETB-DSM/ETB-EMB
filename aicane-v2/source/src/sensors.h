// TF-Luna LiDAR, MPU6050/6500 IMU, NEO-M8N GPS, USB camera.
// Constructors throw when the device is missing.
#pragma once

#include <cerrno>
#include <atomic>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <unistd.h>

#include <opencv2/imgproc.hpp>
#include "jpeg_frame.h"
#include "camera_path.h"

#include "config.h"
#include "logic.h"
#include "util.h"

class Fd {
public:
    Fd(const std::string& path, int flags) : fd_(::open(path.c_str(), flags | O_CLOEXEC)) {
        if (fd_ < 0) throw std::system_error(errno, std::generic_category(), path);
    }
    ~Fd() { ::close(fd_); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    operator int() const { return fd_; }

private:
    int fd_;
};

class I2cDevice {
public:
    I2cDevice(int bus, int address)
        : fd_("/dev/i2c-" + std::to_string(bus), O_RDWR), address_(static_cast<uint16_t>(address)) {}

    // Register read with repeated start, retried because the bus is shared.
    template <size_t N>
    void read(uint8_t reg, uint8_t (&out)[N]) {
        i2c_msg msgs[2] = {{address_, 0, 1, &reg}, {address_, I2C_M_RD, N, out}};
        transfer(msgs, 2);
    }

    void write(uint8_t reg, uint8_t value) {
        uint8_t data[2] = {reg, value};
        i2c_msg msg{address_, 0, 2, data};
        transfer(&msg, 1);
    }

private:
    void transfer(i2c_msg* msgs, uint32_t count) {
        i2c_rdwr_ioctl_data request{msgs, count};
        for (int attempt = 1;; ++attempt) {
            if (ioctl(fd_, I2C_RDWR, &request) == static_cast<int>(count)) return;
            if (attempt == 3) throw std::system_error(errno, std::generic_category(), "i2c");
            sleep_sec(0.002);
        }
    }

    Fd fd_;
    uint16_t address_;
};

class Lidar {
public:
    // Throws if the sensor does not answer. An answer without a usable
    // distance (open space) is a frame with valid() == false.
    LidarFrame read() {
        uint8_t data[4];
        dev_.read(0x00, data);
        return decode_lidar(data);
    }

private:
    I2cDevice dev_{cfg::I2C_BUS, cfg::LIDAR_ADDRESS};
};

class Imu {
public:
    Imu() {
        uint8_t who[1];
        dev_.read(0x75, who);
        id_ = who[0];
        LOG_INFO("IMU bus=%d addr=0x%02x WHO_AM_I=0x%02x", cfg::I2C_BUS, cfg::IMU_ADDRESS, id_);
        if (!supported_imu(id_)) throw std::runtime_error("unknown IMU, no registers written");
        dev_.write(0x6B, 0x80);  // reset
        sleep_sec(0.1);
        dev_.write(0x6B, 0x01);  // wake, gyro PLL clock (steadier than 0x00 on clone chips)
        sleep_sec(0.1);

        uint8_t power[1];
        dev_.read(0x6B, power);
        if (power[0] & 0x40) throw std::runtime_error("IMU still asleep, check wiring and 3.3V");

        dev_.write(0x19, 0x07);  // sample rate divider
        dev_.write(0x1A, 0x03);  // low-pass filter
        dev_.write(0x1B, 0x00);  // gyro +-250 deg/s
        dev_.write(0x1C, 0x10);  // accel +-8 g, allows impact measurement without +-2g clipping
        if (id_ == 0x70) dev_.write(0x1D, 0x03);
        uint8_t ranges[2];
        dev_.read(0x1B, ranges);
        if ((ranges[0] & 0x18) || (ranges[1] & 0x18) != 0x10)
            throw std::runtime_error("IMU range readback mismatch");
    }

    ImuSample read() {
        uint8_t data[14];  // accel, temp and gyro in one burst: one consistent sample
        dev_.read(0x3B, data);
        bool zeros = true, ones = true;
        for (auto b : data) { zeros &= b == 0; ones &= b == 255; }
        if (zeros || ones) throw std::runtime_error("invalid IMU frame");
        return decode_imu(data, id_);
    }

private:
    uint8_t id_ = 0;
    I2cDevice dev_{cfg::I2C_BUS, cfg::IMU_ADDRESS};
};

class Gps {
public:
    Gps() {
        termios tty{};
        if (tcgetattr(fd_, &tty) != 0)
            throw std::system_error(errno, std::generic_category(), cfg::GPS_PORT);
        cfmakeraw(&tty);
        const speed_t speed = cfg::GPS_BAUD == 115200 ? B115200 : cfg::GPS_BAUD == 38400 ? B38400 : B9600;
        if (cfsetspeed(&tty, speed) != 0)
            throw std::system_error(errno, std::generic_category(), "GPS baud rate");
        tty.c_cflag |= CLOCAL | CREAD;
        tty.c_cflag &= ~(CSTOPB | CRTSCTS);
        tty.c_cc[VMIN] = tty.c_cc[VTIME] = 0;
        if (tcsetattr(fd_, TCSANOW, &tty) != 0)
            throw std::system_error(errno, std::generic_category(), cfg::GPS_PORT);
        tcflush(fd_, TCIFLUSH);
    }

    double report_time() const { return updated_; }
    const char* state() const {
        const double now = monotonic_now();
        if (now - updated_ <= cfg::GPS_STALE) return latest_ ? "fix" : "NMEA/no-fix";
        return now - bytes_at_ <= cfg::GPS_STALE ? "UART/no-report" : "no-bytes";
    }
    // Handles whatever has arrived and returns at once, so it never stalls the loop.
    std::optional<Location> read() {
        char chunk[512];
        ssize_t n;
        n = 0;
        for (int i = 0; i < 16 && (n = ::read(fd_, chunk, sizeof chunk)) > 0; ++i)
            feed(chunk, static_cast<size_t>(n));
        if (n < 0 && errno != EAGAIN && errno != EINTR)
            throw std::system_error(errno, std::generic_category(), cfg::GPS_PORT);

        return monotonic_now() - updated_ <= cfg::GPS_STALE ? latest_ : std::nullopt;
    }

private:
    void feed(const char* data, size_t size) {
        bytes_at_ = monotonic_now();
        for (size_t i = 0; i < size; ++i) {
            if (data[i] == '$') line_.clear();
            if (data[i] != '\n') {
                if (line_.size() < 256) line_ += data[i];  // wrong baud rate gives endless lines
                continue;
            }
            if (const auto report = parse_nmea(line_)) {
                latest_ = report->fix;
                updated_ = monotonic_now();
            }
            line_.clear();
        }
    }

    Fd fd_{cfg::GPS_PORT, O_RDONLY | O_NOCTTY | O_NONBLOCK};
    std::string line_;
    std::optional<Location> latest_;
    double bytes_at_ = -1e9;
    double updated_ = -1e9;
};

// V4L2 capture; MJPEG and YUYV, no videoio/FFmpeg dependency.
class Camera {
public:
    Camera() {
        try {
            v4l2_capability cap{};
            control(VIDIOC_QUERYCAP, &cap, "query capabilities");
            const auto caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
            if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING))
                throw std::runtime_error("selected camera node is not a streaming capture device");
            bool accepted = false;
            for (const auto candidate : {V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_YUYV}) {
                if (cfg::CAMERA_FORMAT == "MJPEG" && candidate != V4L2_PIX_FMT_MJPEG) continue;
                if (cfg::CAMERA_FORMAT == "YUYV" && candidate != V4L2_PIX_FMT_YUYV) continue;
                v4l2_fmtdesc desc{};
                desc.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                bool supported = false;
                for (desc.index = 0; ioctl(fd_, VIDIOC_ENUM_FMT, &desc) == 0; ++desc.index)
                    if (desc.pixelformat == candidate) supported = true;
                if (!supported) continue;
                v4l2_format format{};
                format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                format.fmt.pix.width = cfg::CAMERA_WIDTH;
                format.fmt.pix.height = cfg::CAMERA_HEIGHT;
                format.fmt.pix.pixelformat = candidate;
                format.fmt.pix.field = V4L2_FIELD_NONE;
                if (ioctl(fd_, VIDIOC_S_FMT, &format) < 0 || format.fmt.pix.pixelformat != candidate) continue;
                width_ = static_cast<int>(format.fmt.pix.width);
                height_ = static_cast<int>(format.fmt.pix.height);
                if (width_ < 1 || height_ < 1 || width_ > 4096 || height_ > 4096)
                    throw std::runtime_error("camera negotiated invalid dimensions");
                format_ = candidate;
                stride_ = std::max(format.fmt.pix.bytesperline, static_cast<__u32>(width_ * 2));
                accepted = true;
                break;
            }
            if (!accepted) throw std::runtime_error("camera offers no requested MJPEG/YUYV format");
            LOG_INFO("camera node=%s format=%s size=%dx%d", path_.c_str(), format_ == V4L2_PIX_FMT_MJPEG ? "MJPEG" : "YUYV",
                     width_, height_);
            apply_control(V4L2_CID_EXPOSURE_AUTO, cfg::CAMERA_EXPOSURE_MODE);
            apply_control(V4L2_CID_EXPOSURE_ABSOLUTE, cfg::CAMERA_EXPOSURE);
            apply_control(V4L2_CID_GAIN, cfg::CAMERA_GAIN);
            v4l2_streamparm rate{};
            rate.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            rate.parm.capture.timeperframe = {1, static_cast<__u32>(cfg::CAMERA_FPS)};
            if (ioctl(fd_, VIDIOC_S_PARM, &rate) < 0) LOG_WARN("camera FPS setting not accepted");
            v4l2_requestbuffers request{};
            request.count = 2;
            request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            request.memory = V4L2_MEMORY_MMAP;
            control(VIDIOC_REQBUFS, &request, "request buffers");
            if (!request.count) throw std::runtime_error("camera allocated no buffers");
            for (uint32_t i = 0; i < request.count && i < 2; ++i) {
                auto buffer = make_buffer(i);
                control(VIDIOC_QUERYBUF, &buffer, "query buffer");
                void* ptr = mmap(nullptr, buffer.length, PROT_READ, MAP_SHARED, fd_, buffer.m.offset);
                if (ptr == MAP_FAILED) throw std::system_error(errno, std::generic_category(), "camera mmap");
                maps_[count_++] = {ptr, buffer.length};
                control(VIDIOC_QBUF, &buffer, "queue buffer");
            }
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            control(VIDIOC_STREAMON, &type, "start stream");
            streaming_ = true;
        } catch (...) { release(); throw; }
    }
    ~Camera() { release(); }
    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;
    void set_stop_flag(const std::atomic<bool>* flag) { stop_ = flag; }
    double last_frame_time() const { return last_frame_.load(); }
    bool healthy() const { return last_ok_.load() && last_frame_.load() > 0 && monotonic_now() - last_frame_.load() < 15; }
    bool last_read_ok() const { return last_ok_.load(); }

    cv::Mat read_fresh() {
        bool success = false;
        struct ReadState {
            std::atomic<bool>& ok;
            bool& success;
            ~ReadState() { ok = success; }
        } state{last_ok_, success};
        cv::Mat result;
        const double overall_until = monotonic_now() + (cfg::CAMERA_DISCARD_FRAMES + 1) * cfg::CAMERA_TIMEOUT_MS / 1000.0;
        for (int i = 0; i <= cfg::CAMERA_DISCARD_FRAMES; ++i) {
            if (monotonic_now() >= overall_until) return {};
            const double until = monotonic_now() + cfg::CAMERA_TIMEOUT_MS / 1000.0;
            for (;;) {
                if (stop_ && stop_->load()) return {};
                if (monotonic_now() >= until) return {};
                pollfd ready{fd_, POLLIN, 0};
                const int rc = poll(&ready, 1, 50);
                if (rc < 0 && errno == EINTR) continue;
                if (rc < 0 || ready.revents & (POLLERR | POLLHUP | POLLNVAL)) return {};
                if (rc > 0 && ready.revents & POLLIN) break;
            }
            auto buffer = make_buffer(0);
            if (ioctl(fd_, VIDIOC_DQBUF, &buffer) < 0) {
                if (errno == EINTR || errno == EAGAIN) { --i; continue; }
                return {};
            }
            if (buffer.index >= static_cast<uint32_t>(count_)) return {};
            // Always requeue, including when decoding throws.
            try {
                const auto& map = maps_[buffer.index];
                if (i == cfg::CAMERA_DISCARD_FRAMES && !(buffer.flags & V4L2_BUF_FLAG_ERROR) &&
                    buffer.bytesused > 0 && buffer.bytesused <= map.length) {
                    if (format_ == V4L2_PIX_FMT_MJPEG) {
                        result = jpeg_frame::decode(map.start, buffer.bytesused);
                    } else {
                        const size_t needed = static_cast<size_t>(height_ - 1) * stride_ +
                                              static_cast<size_t>(width_) * 2;
                        if (buffer.bytesused >= needed && needed <= map.length) {
                            const cv::Mat yuyv(height_, width_, CV_8UC2, map.start, stride_);
                            cv::cvtColor(yuyv, result, cv::COLOR_YUV2BGR_YUYV);
                        }
                    }
                }
            } catch (...) { ioctl(fd_, VIDIOC_QBUF, &buffer); throw; }
            control(VIDIOC_QBUF, &buffer, "requeue buffer");
        }
        if (!result.empty()) { last_frame_ = monotonic_now(); success = true; }
        return result;
    }
private:
    static v4l2_buffer make_buffer(uint32_t index) {
        v4l2_buffer b{};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = index;
        return b;
    }
    void control(unsigned long request, void* arg, const char* what) {
        int rc;
        do { rc = ioctl(fd_, request, arg); } while (rc < 0 && errno == EINTR);
        if (rc < 0) throw std::system_error(errno, std::generic_category(), std::string("camera ") + what);
    }
    void apply_control(uint32_t id, int value) {
        if (value < 0) return; // preserve camera settings unless explicitly configured
        v4l2_queryctrl query{}; query.id = id;
        control(VIDIOC_QUERYCTRL, &query, "query control");
        if ((query.flags & V4L2_CTRL_FLAG_DISABLED) || value < query.minimum || value > query.maximum ||
            (query.step > 0 && (value - query.minimum) % query.step != 0))
            throw std::runtime_error("camera control value unsupported");
        if (query.type == V4L2_CTRL_TYPE_MENU) {
            v4l2_querymenu menu{}; menu.id = id; menu.index = value;
            control(VIDIOC_QUERYMENU, &menu, "query menu value");
        }
        v4l2_control setting{}; setting.id = id; setting.value = value;
        control(VIDIOC_S_CTRL, &setting, "set control");
    }
    void release() noexcept {
        if (streaming_) { int type = V4L2_BUF_TYPE_VIDEO_CAPTURE; ioctl(fd_, VIDIOC_STREAMOFF, &type); }
        streaming_ = false;
        for (int i = 0; i < count_; ++i) munmap(maps_[i].start, maps_[i].length);
        count_ = 0;
    }
    struct Map { void* start; size_t length; };
    std::string path_=camera_path(cfg::CAMERA_DEVICE);
    Fd fd_{path_, O_RDWR | O_NONBLOCK};
    Map maps_[2]{};
    int count_ = 0, width_ = 0, height_ = 0;
    uint32_t stride_ = 0, format_ = 0;
    bool streaming_ = false;
    const std::atomic<bool>* stop_ = nullptr;
    std::atomic<double> last_frame_{0};
    std::atomic<bool> last_ok_{false};
};
