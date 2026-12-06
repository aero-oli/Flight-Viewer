#pragma once
#include "map_tiles.h"

#include <windows.h>
#include <memory>

namespace flight::maps {

inline constexpr UINT tiles_changed = WM_APP + 2;
struct TilePixels { Key key; Pixels pixels; };
struct Results {
    std::vector<TilePixels> tiles;
    bool settled = false;
};

class Download {
    struct State;
    std::shared_ptr<State> state;
    static void run(std::shared_ptr<State> work);
public:
    explicit Download(HWND window);
    ~Download();
    Download(const Download&) = delete;
    Download& operator=(const Download&) = delete;

    // Replace pending work with the current viewport. An in-flight GET can finish.
    void request(std::vector<Key> keys, std::wstring refresh_thumbnail = {});
    Results take();
};

}
