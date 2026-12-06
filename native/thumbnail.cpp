#include "dataflash.h"
#include "map_tiles.h"

#include <windows.h>
#include <objidl.h>
#include <thumbcache.h>

#include <algorithm>
#include <cmath>

namespace {
constexpr size_t preview_limit = 8 * 1024 * 1024;
namespace maps = flight::maps;

struct Stream {
    IStream* source;
    size_t consumed = 0;
};

size_t read_prefix(void* context, std::span<uint8_t> out) {
    auto& stream = *static_cast<Stream*>(context);
    const auto length = std::min(out.size(), preview_limit - stream.consumed);
    if (!length) return 0;
    ULONG read = 0;
    const auto hr = stream.source->Read(out.data(), static_cast<ULONG>(length), &read);
    if (FAILED(hr)) throw hr;
    if (read > length) throw STG_E_READFAULT;
    stream.consumed += read;
    return read;
}

bool cached_background(HDC dc, int size, float height, double x, double y, double scale,
                       const maps::Projection& projection) {
    if (size < 96) return false;
    const double half_w = size * 0.5 / scale, half_h = height * 0.5 / scale;
    const maps::Bounds bounds{x - half_w, y - half_h, x + half_w, y + half_h};
    const auto preferred = maps::zoom_at(projection, scale);
    const auto deadline = GetTickCount64() + 32;
    unsigned remaining = 40;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = maps::tile_size;
    info.bmiHeader.biHeight = -maps::tile_size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const auto col = [&](double east) { return static_cast<int>(std::lround(size * 0.5 + (east - x) * scale)); };
    const auto row = [&](double north) { return static_cast<int>(std::lround(height * 0.5 - (north - y) * scale)); };
    for (const auto offset : {0, 1, 2, -1, -2}) {
        bool drawn = false;
        for (const auto& tile : maps::cover(projection, bounds, preferred + offset, 25)) {
            if (!remaining || GetTickCount64() > deadline) return drawn;
            --remaining;
            const auto pixels = maps::cached_tile(tile.key);
            if (pixels.empty()) continue;
            const auto [west, south, east, north] = tile.bounds;
            const int left = col(west), top = row(north);
            if (StretchDIBits(dc, left, top, col(east) - left, row(south) - top,
                0, 0, maps::tile_size, maps::tile_size, pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY) != GDI_ERROR) drawn = true;
        }
        if (drawn) return true;
    }
    return false;
}

HBITMAP draw(std::span<const flight::Point> path, const std::optional<flight::Coordinates>& origin,
             int size, bool partial) {
    std::optional<maps::Projection> projection;
    if (origin && std::abs(origin->latitude) < maps::latitude_limit) projection.emplace(*origin);
    const auto north_metres = [&](float north) { return projection ? static_cast<float>(projection->north(north)) : north; };
    float min_x = path.front().east, max_x = min_x;
    float min_y = north_metres(path.front().north), max_y = min_y;
    bool connected = false;
    for (size_t i = 0; i < path.size(); ++i) {
        const auto& p = path[i];
        min_x = std::min(min_x, p.east);
        max_x = std::max(max_x, p.east);
        const auto north = north_metres(p.north);
        min_y = std::min(min_y, north);
        max_y = std::max(max_y, north);
        connected |= i != 0 && !p.starts_segment &&
            (p.east != path[i - 1].east || p.north != path[i - 1].north);
    }
    const float range = std::max(max_x - min_x, max_y - min_y);
    if (!connected || range < 2) return nullptr;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap) return nullptr;
    const auto dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DeleteObject(bitmap);
        return nullptr;
    }
    const auto old = SelectObject(dc, bitmap);
    const RECT square{0, 0, size, size};
    const auto paper = CreateSolidBrush(RGB(242, 247, 250));
    FillRect(dc, &square, paper ? paper : GetSysColorBrush(COLOR_WINDOW));
    if (paper) DeleteObject(paper);

    const auto grid = CreatePen(PS_SOLID, 1, RGB(207, 221, 230));
    if (grid) {
        const auto old_pen = SelectObject(dc, grid);
        for (int i = 1; i < 4; ++i) {
            const int position = size * i / 4;
            MoveToEx(dc, 0, position, nullptr);
            LineTo(dc, size, position);
            MoveToEx(dc, position, 0, nullptr);
            LineTo(dc, position, size);
        }
        SelectObject(dc, old_pen);
        DeleteObject(grid);
    }

    const int footer = partial && size >= 64 ? 17 : 0;
    const float plot_height = static_cast<float>(size - footer);
    const float scale = (plot_height - std::max(8.0f, plot_height * 0.20f)) / range;
    const float centre_x = (min_x + max_x) * 0.5f, centre_y = (min_y + max_y) * 0.5f;
    bool map_drawn = false;
    if (projection) {
        try { map_drawn = cached_background(dc, size, plot_height, centre_x, centre_y, scale, *projection); }
        catch (...) { map_drawn = false; }
    }
    // Use a different trace colour and an explicit label when drawing a prefix.
    const auto pen = CreatePen(PS_SOLID, std::max(1, size / 56), partial ? RGB(166, 96, 33) : RGB(30, 101, 146));
    const auto screen = [&](const flight::Point& p) {
        return POINT{std::lround(size * 0.5f + (p.east - centre_x) * scale),
            std::lround(plot_height * 0.5f - (north_metres(p.north) - centre_y) * scale)};
    };
    if (pen) {
        const auto old_pen = SelectObject(dc, pen);
        for (size_t i = 0; i < path.size(); ++i) {
            const auto p = screen(path[i]);
            if (!i || path[i].starts_segment) MoveToEx(dc, p.x, p.y, nullptr);
            else LineTo(dc, p.x, p.y);
        }
        SelectObject(dc, old_pen);
        DeleteObject(pen);
    }
    const auto mark = [&](const flight::Point& point, COLORREF colour) {
        const auto p = screen(point);
        const int radius = std::max(2, size / 34);
        const auto brush = CreateSolidBrush(colour);
        if (!brush) return;
        const auto old_brush = SelectObject(dc, brush);
        const auto old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, p.x - radius, p.y - radius, p.x + radius + 1, p.y + radius + 1);
        SelectObject(dc, old_pen);
        SelectObject(dc, old_brush);
        DeleteObject(brush);
    };
    mark(path.front(), RGB(20, 121, 88));
    if (!partial) mark(path.back(), RGB(161, 55, 63));
    if (footer) {
        SetTextColor(dc, RGB(100, 61, 31));
        SetBkMode(dc, TRANSPARENT);
        const auto font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        RECT label{0, size - footer, size, size};
        DrawTextW(dc, L"Partial flight", -1, &label, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        SelectObject(dc, font);
    }
    if (map_drawn) {
        SetTextColor(dc, RGB(24, 54, 73));
        SetBkColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, OPAQUE);
        const auto font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        RECT attribution{2, 1, size - 2, 17};
        DrawTextW(dc, size >= 175 ? maps::credit : L"© OpenStreetMap", -1, &attribution, DT_RIGHT | DT_SINGLELINE);
        SelectObject(dc, font);
    }

    SelectObject(dc, old);
    // GDI leaves the high byte at zero. Give Explorer an explicitly opaque DIB.
    GdiFlush();
    auto* argb = static_cast<uint32_t*>(pixels);
    for (int i = 0; i < size * size; ++i) argb[i] |= 0xff000000u;
    DeleteDC(dc);
    return bitmap;
}
}

HRESULT make_flight_thumbnail(IStream* stream, UINT size, HBITMAP* image) {
    if (size < 24) return E_FAIL;
    if (const auto hr = stream->Seek({}, STREAM_SEEK_SET, nullptr); FAILED(hr)) return hr;
    Stream reader{stream};
    const auto log = flight::parse(read_prefix, &reader);
    if (log.path.size() < 2) return E_FAIL;
    STATSTG stat{};
    const bool partial = log.damaged || (reader.consumed == preview_limit &&
        (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > reader.consumed));
    *image = draw(log.path, log.path_origin, static_cast<int>(std::min<UINT>(size, 256)), partial);
    return *image ? S_OK : E_FAIL;
}
