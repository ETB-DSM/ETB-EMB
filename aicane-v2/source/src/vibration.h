// One or two motors, Linux GPIO character-device v2 API (kernel >= 5.10).
#pragma once
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/gpio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdexcept>
#include <system_error>
#include "config.h"
#include "patterns.h"
#include "util.h"

class Vibration {
public:
    Vibration() {
        const int chip = ::open(cfg::GPIO_CHIP.c_str(), O_RDONLY | O_CLOEXEC);
        if (chip < 0) throw std::system_error(errno, std::generic_category(), cfg::GPIO_CHIP);
        gpio_v2_line_request req{};
        req.offsets[0] = static_cast<__u32>(cfg::VIBRATION_GPIO);
        if (dual_) req.offsets[1] = static_cast<__u32>(cfg::VIBRATION_RIGHT_GPIO);
        req.num_lines = dual_ ? 2 : 1;
        std::snprintf(req.consumer, sizeof req.consumer, "aicane-vibration");
        req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
        if (cfg::VIBRATION_ACTIVE_LOW) req.config.flags |= GPIO_V2_LINE_FLAG_ACTIVE_LOW;
        req.config.num_attrs = 1;
        req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
        req.config.attrs[0].attr.values = 0; // acquire atomically in the OFF state
        req.config.attrs[0].mask = mask_;
        const int rc = ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req);
        const int error = errno;
        ::close(chip);
        if (rc < 0) throw std::system_error(error, std::generic_category(), "request motor GPIO line");
        fd_ = req.fd;
        LOG_INFO("motor GPIO offsets: primary=%d right=%d mode=%s", cfg::VIBRATION_GPIO,
                 cfg::VIBRATION_RIGHT_GPIO, dual_ ? "dual" : "single");
    }
    ~Vibration() { off(); if (fd_ >= 0) ::close(fd_); }
    Vibration(const Vibration&) = delete;
    Vibration& operator=(const Vibration&) = delete;
    void play(Pattern pattern) {
        const bool accepted = playback_.start(pattern, monotonic_now());
        tick();
        if (accepted && pattern_priority(pattern) < 70)
            LOG_INFO("motor cue=%s", motor_side(pattern,dual_));
    }
    void tick() {
        try { set(playback_.outputs(monotonic_now(),dual_)); }
        catch (const std::exception& e) { playback_.cancel(); off(); throw std::runtime_error(e.what()); }
    }
    void cancel_navigation() { playback_.cancel_navigation(); tick(); }
    void off() noexcept {
        playback_.cancel();
        try { set(0,true); } catch (const std::exception& e) { LOG_ERROR("motor OFF failed: %s", e.what()); }
    }
    bool blocks_direction() const {
        const auto p=playback_.active();
        return p && pattern_priority(*p)>=10;
    }
    bool busy() const { return playback_.active().has_value(); }
private:
    void set(unsigned bits, bool force=false) {
        if (!force && bits == last_) return;
        gpio_v2_line_values values{};
        values.mask = mask_;
        values.bits = bits;
        if (ioctl(fd_, GPIO_V2_LINE_SET_VALUES_IOCTL, &values) < 0)
            throw std::system_error(errno, std::generic_category(), "motor GPIO output");
        last_ = bits;
    }
    int fd_ = -1;
    const bool dual_ = cfg::VIBRATION_RIGHT_GPIO >= 0;
    const unsigned mask_ = dual_ ? 3u : 1u;
    unsigned last_ = 0;
    PatternPlayback playback_;
};
