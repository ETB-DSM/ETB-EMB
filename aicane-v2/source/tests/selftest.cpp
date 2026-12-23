// Checks all decision logic without hardware or network.
#include <cstdio>
#include <cstdlib>

#include "logic.h"

#define CHECK(condition)                                                \
    do {                                                                \
        if (!(condition)) {                                             \
            std::printf("FAIL line %d: %s\n", __LINE__, #condition);    \
            std::exit(1);                                               \
        }                                                               \
    } while (0)

static bool close_to(double a, double b, double tolerance = 1e-6) {
    return std::abs(a - b) < tolerance;
}

static void lidar() {
    RangeFilter r;
    CHECK(r.update(500,0)==Risk::Unknown);
    CHECK(r.update(500,1)==Risk::Unknown);
    CHECK(r.update(500,2)==Risk::Safe);
    CHECK(r.update(20,3)==Risk::Danger);
    CHECK(r.update(500,4)==Risk::Danger);
    CHECK(r.update(500,4)==Risk::Danger);
    CHECK(r.update(500,5)==Risk::Danger);
    CHECK(r.update(500,6)==Risk::Safe);
    CHECK(r.update({},7)==Risk::Unknown);
    FaultLatch fault;
    CHECK(!fault.update(true,0,3));
    CHECK(fault.update(true,3,3));
    CHECK(!fault.update(true,4,3));
    CHECK(!fault.update(false,5,3));
    CHECK(fault.update(true,6,0));
    CHECK(decode_lidar({0x2C, 0x01, 0xF4, 0x01}).distance_cm == 300);
    CHECK(decode_lidar({0x2C, 0x01, 0xF4, 0x01}).valid());
    CHECK(!decode_lidar({0x2C, 0x01, 10, 0}).valid());        // weak signal
    CHECK(!decode_lidar({0x2C, 0x01, 0xFF, 0xFF}).valid());   // overexposed
    CHECK(!decode_lidar({0, 0, 0xF4, 0x01}).valid());         // no distance
    CHECK(!decode_lidar({0xFF, 0xFF, 0xF4, 0x01}).valid()); // out of specified range
    CHECK(!decode_lidar({10, 0, 0xF4, 0x01}).valid());       // inside blind zone
    CHECK(!decode_lidar({0x21, 0x03, 0xF4, 0x01}).valid()); // 801 cm

    CHECK(classify_distance({}) == Risk::Unknown);
    CHECK(classify_distance(0) == Risk::Unknown);
    CHECK(classify_distance(50) == Risk::Danger);
    CHECK(classify_distance(51) == Risk::Warning);
    CHECK(classify_distance(100) == Risk::Warning);
    CHECK(classify_distance(101) == Risk::Notice);
    CHECK(classify_distance(151) == Risk::Safe);
}

static void imu() {
    // az = +1 g, gx = -131 -> -1 deg/s, temperature raw 0
    const uint8_t raw[14] = {0, 0, 0, 0, 0x10, 0, 0, 0, 0xFF, 0x7D, 0, 0, 0, 0};
    const ImuSample s = decode_imu(raw);
    CHECK(close_to(s.az, 1) && close_to(s.gx, -1) && close_to(s.temp, 36.53));
    CHECK(close_to(s.pitch(), 0) && close_to(s.magnitude(), 1));
}

static void falls() {
    const ImuSample upright{0, 0, 1, 0, 0, 0, 0}, lying{1, 0, 0, 0, 0, 0, 0};
    const ImuSample free_fall{0, 0, 0, 0, 0, 0, 0}, impact{3, 0, 0, 0, 0, 0, 0};

    FallDetector d, interrupted, spinning;
    interrupted.update(free_fall,0);
    CHECK(interrupted.update(impact,.6)==Fall::Normal);
    spinning.update(free_fall,0);
    spinning.update(impact,.1);
    auto moving=lying;
    moving.gx=60;
    for(int n=2;n<32;++n) CHECK(spinning.update(moving,.1*n)!=Fall::Detected);
    CHECK(d.update(upright, 0) == Fall::Normal);
    CHECK(d.update(lying, 1.0) == Fall::Normal); // posture alone is not a drop event
    CHECK(d.update(lying, 2.0) == Fall::Normal);
    CHECK(d.update(free_fall, 3.0) == Fall::Suspected);
    CHECK(d.update(impact, 3.2) == Fall::Suspected);
    CHECK(d.update(lying, 3.3) == Fall::Suspected);
    for(int i=1;i<=9;++i) CHECK(d.update(lying,3.3+i*.1)==Fall::Suspected);
    CHECK(d.update(lying, 4.4) == Fall::Detected);
    CHECK(d.update(lying, 4.5) == Fall::Normal); // event latched: no duplicate SOS
    CHECK(d.update(upright, 5.0) == Fall::Normal);
    for(int i=1;i<=9;++i) CHECK(d.update(upright,5+i*.1)==Fall::Normal);
    CHECK(d.update(upright, 6.1) == Fall::Normal);
    CHECK(d.update(free_fall, 7.0) == Fall::Suspected);
    d.reset(); // a missing sample interrupts the sequence
    CHECK(d.update(impact, 7.2) == Fall::Normal);
    CHECK(d.update(free_fall, 8.0) == Fall::Suspected);
    CHECK(d.update(lying, 9.2) == Fall::Normal); // no impact, expire
}

static void gps() {
    const auto gga = parse_nmea("$GNGGA,120000,3723.2475,N,12703.1234,E,1,08,1.0,50,M,,M,,\r");
    CHECK(gga && gga->fix && close_to(gga->fix->latitude, 37.387458, 1e-5) &&
          close_to(gga->fix->longitude, 127.052057, 1e-5));
    const auto rmc = parse_nmea("$GPRMC,120000,A,3723.2475,S,12703.1234,W,0,0,010126,,");
    CHECK(rmc && rmc->fix && rmc->fix->latitude < 0 && rmc->fix->longitude < 0);

    const auto no_fix = parse_nmea("$GPGGA,120000,,,,,0,00,,,M,,M,,");
    CHECK(no_fix && !no_fix->fix);
    CHECK(parse_nmea("$GPRMC,120000,V,,,,,,,010126,,") && !parse_nmea("$GPRMC,1,V,,,,,,,0,,")->fix);

    const char* checked = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
    CHECK(parse_nmea(checked) && parse_nmea(checked)->fix);
    CHECK(!parse_nmea("$GPGGA,123519,4907.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"));  // corrupt

    CHECK(!parse_nmea("") && !parse_nmea("garbage") && !parse_nmea("$GPGSV,1,2,3,4,5,6,7"));
    CHECK(!parse_nmea("$GPGGA,1,xx,N,yy,E,1,"));
    CHECK(!parse_nmea("$GPGGA,1,3,N,1,E,1,"));
    CHECK(!parse_nmea("$GPGGA,1,9923.0,N,12703.1,E,1,"));  // latitude out of range
    CHECK(!parse_nmea("$GPGGA,1,3760.0,N,12703.1,E,1,")); // minutes out of range
    CHECK(!parse_nmea("$GPGGA,1,3723.0,N,12703.1,E,1,*")); // truncated checksum
    CHECK(!parse_nmea("$GPGGA,1,3723.0,N,12703.1,E,1,*ZZ"));
    CHECK(!parse_nmea("$GPGGA,1,3723.0,N,12703.1,E,,")->fix);
}

static void destination() {
    const Location here{37.387458, 127.052057};
    CHECK(distance_m(here, here) < 0.001);
    CHECK(close_to(distance_m({0, 0}, {0, 1}), 111194.9, 1));

    json d = {{"latitude", 37.3876}, {"longitude", "127.052057"}};  // about 16 m, one as a string
    CHECK(is_near_destination(here, d));
    d["radiusM"] = 10;
    CHECK(!is_near_destination(here, d));
    CHECK(!is_near_destination(here, json::object()));
    CHECK(!is_near_destination(here, {{"latitude", nullptr}, {"longitude", 1}}));
    CHECK(!is_near_destination(here, {{"latitude", 91}, {"longitude", 127}}));
    CHECK(selected_destination(json::parse(R"({"data":[{"destinationId":"a"},{"destinationId":"b"}]})"), "b")->at("destinationId") == "b");
    CHECK(!selected_destination(json::parse(R"([{"destinationId":"a"}])"), "missing"));
    CHECK(!selected_destination(json::parse(R"([{"destinationId":"a"}])"), ""));

    CHECK(is_ocr_matched("A동 학생 회관 1층", "학생회관", 0.9));
    CHECK(is_ocr_matched("GOOGLE Store", "google store", 0.6));
    CHECK(!is_ocr_matched("학생회관", "학생회관", 0.59));
    CHECK(!is_ocr_matched("학생회관", "", 0.9));
    CHECK(!is_ocr_matched("", "학생회관", 0.9));
}

static void navigation() {
    const auto action = [](const char* text) { return parse_instruction(json::parse(text)).action; };
    CHECK(action(R"({"action":"left","distanceMeters":3})") == Action::Left);
    CHECK(action(R"({"action":"left","distanceMeters":15})") == Action::PrepareLeft);
    CHECK(action(R"({"action":" RIGHT ","distanceMeters":"15"})") == Action::PrepareRight);
    CHECK(action(R"({"action":"right","distanceMeters":50})") == Action::Straight);
    CHECK(action(R"({"action":"right","distanceMeters":null})") == Action::Right);
    CHECK(action(R"({"action":"arrived"})") == Action::Arrived);
    CHECK(action(R"({"action":"jump"})") == Action::Error);
    CHECK(action(R"({"action":null})") == Action::Error);
    CHECK(action("{}") == Action::None);
    CHECK(action(R"({"action":"left","distanceMeters":-1})") == Action::Error);

    const auto found = [](const char* text) { return find_instruction(json::parse(text)); };
    CHECK(found(R"({"data":{"action":"straight"}})")->action == Action::Straight);
    CHECK(found(R"({"data":{"instruction":{"action":"left"}}})")->action == Action::Left);
    CHECK(found(R"({"action":"right"})")->action == Action::Right);
    CHECK(!found(R"({"data":null})") && !found("[]"));

    const auto first = [](const char* text) { return first_destination(json::parse(text)); };
    CHECK((*first(R"({"data":[{"name":"a"}]})"))["name"] == "a");
    CHECK((*first(R"({"data":{"destinations":[{"name":"b"}]}})"))["name"] == "b");
    CHECK((*first(R"({"destinations":[{"name":"c"}]})"))["name"] == "c");
    CHECK((*first(R"([{"name":"d"}])"))["name"] == "d");
    CHECK(!first(R"({"data":[]})") && !first(R"({"data":null})"));

    CHECK(mock_instruction(0).action == Action::Straight);
    CHECK(mock_instruction(8.1).action == Action::PrepareLeft);
    CHECK(mock_instruction(40.1).action == Action::Straight);
}

int main() {
    lidar();
    imu();
    falls();
    gps();
    destination();
    navigation();
    std::puts("selftest ok");
}
