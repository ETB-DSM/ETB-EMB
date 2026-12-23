#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include "config.h"
#include "job.h"
#include "ble.h"
#include "camera_path.h"
#include "reader.h"
#include "patterns.h"
#include "navigation_age.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    for (const auto p : {Pattern::Left, Pattern::PrepareLeft, Pattern::Right, Pattern::PrepareRight,
                         Pattern::Straight, Pattern::Obstacle, Pattern::SensorFault, Pattern::Notice,
                         Pattern::Error, Pattern::Arrived, Pattern::OcrSearching}) {
        PatternPlayback motors;
        const unsigned want = p==Pattern::Left || p==Pattern::PrepareLeft ? 1 :
                              p==Pattern::Right || p==Pattern::PrepareRight ? 2 : 3;
        CHECK(motors.start(p,0));
        CHECK(motors.outputs(0,true)==want && motors.outputs(0,false)==1);
        CHECK(motors.outputs(3,true)==0);
    }
    PatternPlayback sides;
    CHECK(sides.start(Pattern::Right,0) && sides.outputs(0,true)==2);
    CHECK(sides.outputs(0.25,true)==0 && sides.outputs(0.35,true)==2);
    CHECK(sides.start(Pattern::Obstacle,0.36) && sides.outputs(0.36,true)==3);
    sides.cancel_navigation(); CHECK(sides.outputs(0.4,true)==3);
    sides.cancel(); CHECK(sides.outputs(0.41,true)==0);
    CHECK(sides.start(Pattern::Left,1) && sides.outputs(1,true)==1);
    sides.cancel_navigation(); CHECK(sides.outputs(1.02,true)==0);
    CHECK(camera_path("/dev/video6")=="/dev/video6");
    CHECK(pattern_pulses(Pattern::Arrived).size()==6);
    CHECK(pattern_pulses(Pattern::Arrived)[4].seconds>.5);
    CHECK(pattern_pulses(Pattern::SensorFault).size()==4);
    PatternPlayback alerts;
    CHECK(alerts.start(Pattern::Connected,0));
    CHECK(alerts.start(Pattern::Left,.01));
    CHECK(alerts.start(Pattern::Danger,.02));
    CHECK(!alerts.start(Pattern::Lost,.03));
    ble::Gate status;
    status.accept("BOOT",1,1);
    CHECK(status.signal==Pattern::Boot && !status.online(1));
    status.accept("AUTH",2,2);
    CHECK(status.signal==Pattern::Connected && status.online(2));
    status.accept("LEFT",2.1,2.1);
    status.accept("LOST",2.2,2.2);
    CHECK(status.signal==Pattern::Lost && !status.take(true,2.2));
    ble::Gate scan;
    scan.accept("PING",1,1);
    scan.accept("LEFT",1.1,1.1);
    scan.accept("OCR:0a0b0c0d",1.2,1.2);
    CHECK(scan.scanning(1.3) && scan.take(true,1.3)==Pattern::Left);
    scan.accept("HIT:ffffffff",1.4,1.4);
    CHECK(!scan.hit);
    scan.accept("HIT:0a0b0c0d",1.5,1.5);
    CHECK(scan.hit && !scan.scanning(1.5));
    scan.accept("OCR:1234abcd",1.6,1.6);
    scan.accept("STOP",1.7,1.7);
    CHECK(!scan.scanning(1.7) && !scan.hit);
    scan.accept("PING",2,2);
    scan.accept("OCR:1234abcd",2,2);
    for(int i=1;i<=60;++i) scan.accept("PING",2+i*0.5,2+i*0.5);
    CHECK(!scan.scanning(32));
    scan.accept("OCR:1234abcd",33,33);
    CHECK(!scan.scanning(33));
    ble::Gate g;
    g.accept("LEFT",1,1.1);
    CHECK(g.take(true,1.1)==Pattern::Left && !g.take(true,1.2));
    g.accept("RIGHT",2,2);
    CHECK(!g.take(false,2) && !g.take(true,2.1));
    g.accept("LEFT",3,3.6);
    CHECK(!g.take(true,3.6));
    g.accept("RIGHT",4,4);
    g.accept("STOP",4.1,4.1);
    CHECK(!g.take(true,4.2));
    g.accept("PING",5,5);
    CHECK(g.online(5.3) && !g.online(5.7));
    g.accept("BAD",6,6);
    CHECK(!g.take(true,6));
    PatternPlayback pb;
    CHECK(pb.start(Pattern::Right,0));
    pb.cancel_navigation(); CHECK(!pb.active());
    CHECK(pb.start(Pattern::Obstacle,1));
    pb.cancel_navigation(); CHECK(pb.active()==Pattern::Obstacle);
    CHECK(supported_imu(0x70) && supported_imu(0x68) && !supported_imu(0x72));
    uint8_t raw[14] = {0,0,0,0,16,0};
    CHECK(decode_imu(raw,0x70).az == 1 && decode_imu(raw,0x70).temp == 21);
    CHECK(decode_imu(raw,0x68).temp == 36.53);
    const auto indoor = parse_nmea("$GNGGA,,,,,,0,00,99.99,,,,,,*56");
    CHECK(indoor && !indoor->fix);
    {
        std::atomic<int> calls{0};
        Reader<int,int> slow(true,"retry-test",0.01,[&](int&){
            if (++calls == 1) throw std::runtime_error("expected test fault");
            return 9;
        });
        Reader<int,int> fast(true,"independent-test",0.01,[](int&){return 7;});
        std::optional<int> v;
        for(int i=0;i<100 && !v;++i){sleep_sec(0.005);v=fast.take();}
        CHECK(v && *v==7 && !slow.take());
        v.reset();
        for(int i=0;i<700 && !v;++i){sleep_sec(0.005);v=slow.take();}
        CHECK(v && *v==9);
    }
    CHECK(utc_seconds("1970-01-01T00:00:00Z") == 0.0);
    CHECK(utc_seconds("2026-11-26T09:00:00+09:00") == utc_seconds("2026-11-26T00:00:00Z"));
    CHECK(!utc_seconds("2026-02-29T00:00:00Z"));
    CHECK(!utc_seconds("2026-11-26T00:00:00"));
    const double instant = *utc_seconds("2026-11-26T00:00:10Z");
    const auto instruction = json::parse(R"({"data":{"action":"left","createdAt":"2026-11-26T00:00:00Z"}})");
    CHECK(recent_instruction(instruction, instant, 30)->action == Action::Left);
    CHECK(!recent_instruction(instruction, instant + 31, 30));
    CHECK(!recent_instruction(instruction, instant - 20, 30));
    CHECK(!recent_instruction(json::parse(R"({"action":"left"})"), instant, 30));
    PatternPlayback player;
    CHECK(player.start(Pattern::Left, 0));
    CHECK(player.update(0));
    CHECK(!player.start(Pattern::Right, 0.01));
    CHECK(!player.update(0.09));
    CHECK(player.start(Pattern::Obstacle, 0.1));
    CHECK(!player.start(Pattern::Arrived, 0.11));
    player.cancel_navigation(); CHECK(player.active() == Pattern::Obstacle);
    CHECK(!player.update(2) && !player.active());
    CHECK(player.start(Pattern::Straight, 3));
    player.cancel_navigation(); CHECK(!player.active());
    CHECK(pattern_pulses(Pattern::Left)[0].seconds != pattern_pulses(Pattern::Right)[0].seconds);
    CHECK(player.start(Pattern::Error, 4));
    CHECK(!player.start(Pattern::Straight, 4.1));
    CHECK(player.start(Pattern::SensorFault, 4.2));
    player.cancel(); CHECK(!player.update(4.3));

    Job<int> job;
    std::promise<void> done;
    auto ready = done.get_future();
    CHECK(job.run_every(0, [&done] { done.set_value(); return 42; }));
    ready.wait();
    CHECK(!job.run_every(0, [] { return 7; })); // a ready result cannot be overwritten
    std::optional<int> value;
    for (int i = 0; i < 1000 && !value; ++i) { value = job.take(); sleep_sec(0.001); }
    CHECK(value && *value == 42);
    CHECK(!job.take());
    CHECK(job.run_every(0, [] { return 7; }));
    value.reset();
    for (int i = 0; i < 1000 && !value; ++i) { value = job.take(); sleep_sec(0.001); }
    CHECK(value && *value == 7);

    Job<std::optional<json>> nested;
    CHECK(nested.run_every(0, []() -> std::optional<json> { return {}; }));
    std::optional<std::optional<json>> empty_result;
    for (int i = 0; i < 1000 && !empty_result; ++i) { empty_result = nested.take(); sleep_sec(0.001); }
    CHECK(empty_result && !*empty_result); // failed refresh can clear the previous destination

    const std::filesystem::path temp(argv[1]);
    const auto config = [&](const char* text) { std::ofstream file(temp); file << text; };
    const auto rejects = [&] { try { cfg::load(temp.string()); return false; } catch (const std::exception&) { return true; } };
    config(R"({"camera_width":640,"i2c_bus":1,"vibration_gpio":17})");
    cfg::load(temp.string()); CHECK(cfg::CAMERA_WIDTH == 640 && cfg::I2C_BUS == 1);
    CHECK(cfg::VIBRATION_RIGHT_GPIO==-1);
    config(R"({"vibration_gpio":17,"vibration_right_gpio":27})");
    cfg::load(temp.string()); CHECK(cfg::VIBRATION_RIGHT_GPIO==27);
    config(R"({"vibration_right_gpio":17})"); CHECK(rejects());
    config(R"({"vibration_right_gpio":-2})"); CHECK(rejects());
    config(R"({"vibration_right_gpio":"27"})"); CHECK(rejects());
    config(R"({"camera_width":640.5})"); CHECK(rejects());
    config(R"({"enable_camera":1})"); CHECK(rejects());
    config(R"({"gps_baud":"9600"})"); CHECK(rejects());
    config(R"({"vibration_gpio":18446744073709551615})"); CHECK(rejects());
    config(R"({"camera_wdth":640})"); CHECK(rejects());
    config(R"({"lidar_offset_cm":-2147483648})"); CHECK(rejects());
    cfg::LIDAR_OFFSET_CM = 0;
    config(R"({"mock_navigation":true})"); CHECK(rejects()); cfg::MOCK_NAVIGATION = false;
    config(R"({"camera_format":"bad"})"); CHECK(rejects()); cfg::CAMERA_FORMAT = "auto";
    config(R"({"server_base_url":"http://example.invalid"})"); CHECK(rejects()); cfg::SERVER_BASE_URL.clear();
    std::filesystem::remove(temp);
    std::puts("runtime_test ok (patterns, async results, timestamps, config validation)");
}
