#pragma once

#include <cmath>
#include <utility>

namespace flight {

struct CameraPoint {
    double x, y, z;

    CameraPoint operator+(CameraPoint p) const { return {x + p.x, y + p.y, z + p.z}; }
    CameraPoint operator-(CameraPoint p) const { return {x - p.x, y - p.y, z - p.z}; }
    CameraPoint operator*(double factor) const { return {x * factor, y * factor, z * factor}; }
    double dot(CameraPoint p) const { return x * p.x + y * p.y + z * p.z; }
};

// Orthographic camera in east, north and altitude coordinates.
struct TrajectoryCamera {
    CameraPoint center{};
    CameraPoint right{1, 0, 0}, down{0, -1, 0}, depth{0, 0, -1};

    void reset(bool spatial) {
        *this = {};
        if (!spatial) return;
        constexpr double yaw = -0.62, tilt = 0.69;
        const double sy = std::sin(yaw), cy = std::cos(yaw);
        const double st = std::sin(tilt), ct = std::cos(tilt);
        right = {cy, -sy, 0};
        down = {-st * sy, -st * cy, -ct};
        depth = {ct * sy, ct * cy, -st};
    }

    CameraPoint project(CameraPoint point) const {
        const auto offset = point - center;
        return {right.dot(offset), down.dot(offset), depth.dot(offset)};
    }

    void move(double horizontal, double vertical, double forward = 0) {
        center = center + right * horizontal + down * vertical + depth * forward;
    }

    void yaw(double radians) { rotate(right, depth, -radians); }
    void pitch(double radians) { rotate(down, depth, -radians); }
    void roll(double radians) { rotate(right, down, -radians); }

    // A nearly edge-on ground plane has no useful two-dimensional footprint.
    bool ground_visible() const { return std::abs(depth.z) >= 0.02; }

    std::pair<double, double> ground(double x, double y) const {
        x += right.z * center.z;
        y += down.z * center.z;
        return {center.x + (x * down.y - y * right.y) / depth.z,
                center.y + (right.x * y - down.x * x) / depth.z};
    }

private:
    static void rotate(CameraPoint& a, CameraPoint& b, double radians) {
        const auto first = a;
        const double sine = std::sin(radians), cosine = std::cos(radians);
        a = first * cosine + b * sine;
        b = b * cosine - first * sine;
    }
};

} // namespace flight
