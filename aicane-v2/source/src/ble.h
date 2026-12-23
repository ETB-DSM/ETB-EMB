#pragma once
#include "patterns.h"
#include <string>
#include <cstdint>
#include <optional>

namespace ble {
inline std::optional<Pattern> direction(const std::string& cmd) {
    if (cmd=="LEFT") return Pattern::Left;
    if (cmd=="RIGHT") return Pattern::Right;
    if (cmd=="STRAIGHT") return Pattern::Straight;
    if (cmd=="PREP_LEFT") return Pattern::PrepareLeft;
    if (cmd=="PREP_RIGHT") return Pattern::PrepareRight;
    return {};
}
struct Gate {
    std::optional<Pattern> signal;
    std::string scan;
    double deadline = 0;
    bool hit = false;
    void stop_scan() { scan.clear(); deadline=0; hit=false; }
    bool scanning(double now) const { return !scan.empty() && online(now) && now < deadline; }
    double seen = -1e9;
    std::optional<Pattern> pending;
    void reset() { stop_scan(); seen = -1e9; pending.reset(); }
    bool online(double now) const { return now >= seen && now - seen <= 0.65; }
    void accept(const std::string& cmd, double at, double now) {
        if (cmd=="LOST") { reset(); signal=Pattern::Lost; return; }
        if (cmd=="STOP" || now < at || now-at>0.45 || at<seen) { reset(); return; }
        if (cmd=="BOOT") { signal=Pattern::Boot; return; }
        if (cmd=="AUTH") { signal=Pattern::Connected; seen=at; return; }
        if (cmd=="BATTERY") { signal=Pattern::BatteryLow; return; }
        if (!online(now) || (!scan.empty() && now>=deadline)) stop_scan();
        if (cmd.size()==12 && cmd.compare(0,4,"OCR:")==0 &&
            cmd.find_first_not_of("0123456789abcdef",4)==std::string::npos) {
            if (online(now)) { scan=cmd.substr(4); deadline=at+30; hit=false; }
            return;
        }
        if (cmd=="OCR_OFF") { stop_scan(); return; }
        if (cmd.size()==12 && cmd.compare(0,4,"HIT:")==0) {
            if (scanning(now) && cmd.substr(4)==scan) { stop_scan(); hit=true; }
            return;
        }
        if (cmd=="PING") { seen=at; return; }
        pending=direction(cmd);
        if (!pending) { reset(); return; }
        seen=at;
    }
    std::optional<Pattern> take(bool clear, double now) {
        auto result=pending;
        pending.reset();
        if (clear && online(now)) return result;
        return {};
    }
};
}
#ifdef __linux__
#include <sys/socket.h>
#include <time.h>
#include <cerrno>
#include <cstring>
#include "util.h"
namespace ble {
struct Link {
    int fd;
    Gate gate;
    explicit Link(int channel):fd(channel){}
    double clock_now() const {
        timespec t{};
        clock_gettime(CLOCK_MONOTONIC,&t);
        return t.tv_sec+t.tv_nsec/1e9;
    }
    void reply(const char* msg) const {
        if(fd>=0) ::send(fd,msg,std::strlen(msg),MSG_DONTWAIT|MSG_NOSIGNAL);
    }
    bool poll() {
        bool cancel=false;
        for(int i=0;fd>=0 && i<32;++i) {
            char b[40];
            const auto n=::recv(fd,b,sizeof b,MSG_DONTWAIT|MSG_TRUNC);
            if(n<0 && (errno==EAGAIN || errno==EINTR)) break;
            if(n<=0) { fd=-1; gate.reset(); LOG_WARN("BLE bridge closed; sensors continue"); return true; }
            if(n<=8 || n>static_cast<ssize_t>(sizeof b)) {gate.reset();cancel=true;continue;}
            double at;
            std::memcpy(&at,b,8);
            std::string cmd(b+8,n-8);
            gate.accept(cmd,at,clock_now());
            if(!gate.online(clock_now())) {
                cancel=true;
                if (direction(cmd)) reply("BLOCKED");
            }
            if(cmd!="PING" && cmd.find(':')==std::string::npos) LOG_INFO("BLE input=%s",cmd.c_str());
        }
        return cancel || !gate.online(clock_now());
    }
};
}
#endif
