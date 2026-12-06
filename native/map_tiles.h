#pragma once
#include "dataflash.h"

#include <compare>

namespace flight::maps {

inline constexpr int tile_size = 256;
inline constexpr int max_tile_zoom = 22;
inline constexpr double latitude_limit = 85.0511287798066;
inline constexpr wchar_t credit[] = L"© Google Maps";
inline constexpr wchar_t copyright_url[] = L"https://www.google.com/maps";

struct Bounds {
    double west, south, east, north;
};

// Coordinates are Web Mercator scaled to local metres at the path origin.
class Projection {
    double x_, y_, world_, latitude_;
public:
    explicit Projection(Coordinates origin);
    double north(double local_north) const;
    double world() const { return world_; }
    double tile_x(double east) const { return x_ + east / world_; }
    double tile_y(double north) const { return y_ - north / world_; }
    double east_at(double x) const { return (x - x_) * world_; }
    double north_at(double y) const { return (y_ - y) * world_; }
};

struct Key {
    int zoom, x, y;
    auto operator<=>(const Key&) const = default;
};
struct Tile { Key key; Bounds bounds; };

int zoom_at(const Projection& projection, double pixels_per_metre);
std::vector<Tile> cover(const Projection& projection, Bounds bounds, int zoom, size_t limit);
std::wstring url(Key key);
using Pixels = std::vector<uint8_t>;
Pixels decode_tile(std::span<uint8_t> data);

// Local Windows URL cache only. Safe to call from the thumbnail provider.
Pixels cached_tile(Key key);

}
