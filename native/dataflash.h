#pragma once

#include <array>
#include <bitset>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace flight {

inline constexpr size_t probe_bytes = 256 * 1024;
inline constexpr size_t instance_count = 8;
inline constexpr float unknown_height = std::numeric_limits<float>::quiet_NaN();
inline constexpr double radians_per_degree = std::numbers::pi / 180;
inline constexpr double metres_per_degree = 6371008.8 * radians_per_degree;

struct Point {
    double time;
    float east;
    float north;
    float height;
    bool starts_segment;
};

struct Interval { double start, end; };
struct Coordinates { double latitude, longitude; };

struct Log {
    bool recognized = false;
    bool damaged = false;
    std::string vehicle, firmware, hardware;
    std::optional<std::chrono::sys_seconds> start_utc;
    std::optional<unsigned> system_id;
    std::optional<int32_t> board_serial;
    std::optional<double> duration, armed, airborne, distance, from_home, altitude;
    std::optional<double> max_speed, average_speed;
    std::array<std::optional<double>, instance_count> battery;
    std::optional<unsigned> flight_count, fix;
    std::bitset<256> modes;
    std::vector<Interval> flights;
    std::vector<Point> path;
    std::optional<Coordinates> path_origin;
};

// The reader fills the requested span unless it reaches EOF or throws on I/O failure.
using Read = size_t (*)(void*, std::span<uint8_t>);
Log inspect(std::span<const uint8_t> prefix, bool whole_file);
Log parse(Read read, void* source, std::stop_token stop = {});
std::wstring mode_name(std::string_view vehicle, unsigned mode);

}
