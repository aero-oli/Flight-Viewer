#include "map_tiles.h"

#include <windows.h>
#include <wininet.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace flight::maps {
namespace {
using Microsoft::WRL::ComPtr;
constexpr size_t max_tile_bytes = 512 * 1024;
constexpr size_t stride = tile_size * 4;

double mercator_y(double latitude) {
    const double phi = std::clamp(latitude, -latitude_limit, latitude_limit) * radians_per_degree;
    return 0.5 - std::asinh(std::tan(phi)) / (2 * std::numbers::pi);
}

struct CacheStream {
    HANDLE handle;
    ~CacheStream() { if (handle) UnlockUrlCacheEntryStream(handle, 0); }
};

}

Pixels decode_tile(std::span<uint8_t> data) {
    constexpr std::array<uint8_t, 8> png_signature{137, 80, 78, 71, 13, 10, 26, 10};
    const bool png = data.size() >= png_signature.size() && std::ranges::equal(data.first(png_signature.size()), png_signature);
    const bool jpeg = data.size() >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff;
    if ((!png && !jpeg) || data.size() > max_tile_bytes) return {};
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) return {};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width = 0, height = 0;
    if (FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(data.data(), static_cast<DWORD>(data.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        width != tile_size || height != tile_size ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    Pixels pixels(stride * tile_size);
    if (FAILED(converter->CopyPixels(nullptr, static_cast<UINT>(stride),
                                    static_cast<UINT>(pixels.size()), pixels.data()))) return {};
    return pixels;
}

Projection::Projection(Coordinates origin)
    : x_((origin.longitude + 180) / 360), y_(mercator_y(origin.latitude)),
      world_(360 * metres_per_degree * std::cos(origin.latitude * radians_per_degree)),
      latitude_(origin.latitude) {}

double Projection::north(double local_north) const {
    return north_at(mercator_y(latitude_ + local_north / metres_per_degree));
}

int zoom_at(const Projection& projection, double pixels_per_metre) {
    const double level = std::log2(projection.world() * pixels_per_metre / tile_size);
    return static_cast<int>(std::floor(std::clamp(level, 0.0, double(max_tile_zoom)) + 0.5));
}

std::vector<Tile> cover(const Projection& projection, Bounds bounds, int zoom, size_t limit) {
    if (zoom < 0 || zoom > max_tile_zoom) return {};
    const int count = 1 << zoom;
    const auto col = [&](double east) { return std::clamp(projection.tile_x(east), -2.0, 3.0) * count; };
    const auto row = [&](double north) { return std::clamp(projection.tile_y(north), 0.0, 1.0) * count; };
    const auto x0 = static_cast<int>(std::floor(col(bounds.west)));
    const auto x1 = static_cast<int>(std::ceil(col(bounds.east)));
    const auto y0 = static_cast<int>(std::floor(row(bounds.north)));
    const auto y1 = static_cast<int>(std::ceil(row(bounds.south)));
    if (x1 <= x0 || y1 <= y0 || static_cast<size_t>(x1 - x0) * (y1 - y0) > limit) return {};
    std::vector<Tile> result;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            result.push_back({{zoom, (x % count + count) % count, y},
                {projection.east_at(double(x) / count), projection.north_at(double(y + 1) / count),
                 projection.east_at(double(x + 1) / count), projection.north_at(double(y) / count)}});
        }
    }
    return result;
}

std::wstring url(Key key) {
    return std::format(L"https://mt1.google.com/vt/lyrs=y&x={}&y={}&z={}", key.x, key.y, key.zoom);
}

Pixels cached_tile(Key key) {
    alignas(INTERNET_CACHE_ENTRY_INFOW) std::array<uint8_t, 8192> buffer{};
    auto* entry = reinterpret_cast<INTERNET_CACHE_ENTRY_INFOW*>(buffer.data());
    entry->dwStructSize = sizeof(*entry);
    DWORD bytes = static_cast<DWORD>(buffer.size());
    const auto address = url(key);
    CacheStream stream{RetrieveUrlCacheEntryStreamW(address.c_str(), entry, &bytes, TRUE, 0)};
    if (!stream.handle || entry->dwSizeHigh != 0 || entry->dwSizeLow == 0 || entry->dwSizeLow > max_tile_bytes) return {};
    std::vector<uint8_t> data(entry->dwSizeLow);
    DWORD read = entry->dwSizeLow;
    if (!ReadUrlCacheEntryStream(stream.handle, 0, data.data(), &read, 0) || read != data.size()) return {};
    return decode_tile(data);
}

}
