#include "tile_download.h"

#include <shlobj.h>
#include <thumbcache.h>
#include <wininet.h>
#include <wrl/client.h>

#include <algorithm>
#include <mutex>
#include <thread>

namespace flight::maps {
namespace {
using Microsoft::WRL::ComPtr;

struct CloseInternet { void operator()(void* handle) const { InternetCloseHandle(handle); } };
using InternetHandle = std::unique_ptr<void, CloseInternet>;

struct Fetched {
    Pixels pixels;
    bool stop_batch = false;
    bool blocked = false;
};

Fetched fetch(HINTERNET session, Key key) {
    if (!session) return {{}, true, false};
    const auto address = url(key);
    const InternetHandle response{InternetOpenUrlW(session, address.c_str(), nullptr, 0,
        INTERNET_FLAG_NO_AUTH | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_AUTO_REDIRECT | INTERNET_FLAG_NO_UI, 0)};
    if (!response) return {{}, true, false};
    DWORD status = 0, size = sizeof(status);
    if (!HttpQueryInfoW(response.get(), HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, nullptr)) {
        return {{}, true, false};
    }
    if (status != 200) return {{}, true, status == 403 || status == 429};

    std::array<uint8_t, 16384> chunk;
    std::vector<uint8_t> data;
    for (;;) {
        DWORD read = 0;
        if (!InternetReadFile(response.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &read)) return {{}, true, false};
        if (!read) break;  // WinINet commits a cache entry after the body reaches EOF.
        if (data.size() + read > 512 * 1024) return {{}, true, false};
        data.insert(data.end(), chunk.begin(), chunk.begin() + read);
    }
    return {decode_tile(data), false, false};
}

void refresh_thumbnail(const std::wstring& path) {
    // The shell cache can retain a previously rendered grid thumbnail for an unchanged BIN.
    ComPtr<IShellItem> item;
    ComPtr<IThumbnailCache> cache;
    const CLSID local_cache{0x50ef4544, 0xac9f, 0x4a8e, {0xb2, 0x1b, 0x8a, 0x26, 0x18, 0x0d, 0xb1, 0x3f}};
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        FAILED(CoCreateInstance(local_cache, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&cache)))) return;
    ComPtr<ISharedBitmap> bitmap;
    if (SUCCEEDED(cache->GetThumbnail(item.Get(), 256, WTS_FORCEEXTRACTION, &bitmap, nullptr, nullptr))) {
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path.c_str(), nullptr);
    }
}

struct ComApartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
}

struct Download::State {
    std::mutex mutex;
    HWND window;
    std::vector<Key> pending;
    std::wstring refresh;
    Results results;
    uint64_t revision = 0;
    bool running = false, blocked = false, downloaded = false;

    explicit State(HWND hwnd) : window(hwnd) {}
};

Download::Download(HWND window) : state(std::make_shared<State>(window)) {}
Download::~Download() {
    const std::lock_guard lock(state->mutex);
    state->window = nullptr;
    state->pending.clear();
    state->refresh.clear();
}

void Download::request(std::vector<Key> keys, std::wstring thumbnail) {
    const std::lock_guard lock(state->mutex);
    ++state->revision;
    state->pending = std::move(keys);
    std::ranges::reverse(state->pending);
    state->refresh = std::move(thumbnail);
    state->downloaded = false;
    state->results.settled = false;
    if (state->blocked) state->pending.clear();
    if (state->pending.empty()) {
        state->results.settled = true;
        PostMessageW(state->window, tiles_changed, 0, 0);
    } else if (!state->running) {
        state->running = true;
        try {
            // This worker owns its state and never waits on the UI. A closed viewer
            // drops the queue immediately even if WinINet is still finishing a GET.
            std::thread(run, state).detach();
        } catch (...) {
            state->running = false;
            state->results.settled = true;
            PostMessageW(state->window, tiles_changed, 0, 0);
        }
    }
}

Results Download::take() {
    const std::lock_guard lock(state->mutex);
    Results result;
    std::swap(result, state->results);
    return result;
}

void Download::run(std::shared_ptr<State> work) {
    const ComApartment apartment;
    const InternetHandle session{InternetOpenW(L"ArduPilotFlightViewer/0.2 (+https://github.com/aero-oli/Flight-Viewer)",
                                               INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0)};
    if (session) {
        DWORD timeout = 3000;
        for (const auto option : {INTERNET_OPTION_CONNECT_TIMEOUT, INTERNET_OPTION_RECEIVE_TIMEOUT, INTERNET_OPTION_SEND_TIMEOUT}) {
            InternetSetOptionW(session.get(), option, &timeout, sizeof(timeout));
        }
        DWORD retries = 1;
        InternetSetOptionW(session.get(), INTERNET_OPTION_CONNECT_RETRIES, &retries, sizeof(retries));
    }
    for (;;) {
        Key key{};
        uint64_t revision = 0;
        std::wstring refresh;
        {
            const std::lock_guard lock(work->mutex);
            if (!work->window || work->pending.empty()) {
                work->running = false;
                if (work->window) {
                    if (work->downloaded) refresh = std::move(work->refresh);
                    work->results.settled = true;
                    PostMessageW(work->window, tiles_changed, 0, 0);
                }
            } else {
                key = work->pending.back();
                work->pending.pop_back();
                revision = work->revision;
            }
        }
        if (!revision) {
            if (!refresh.empty()) refresh_thumbnail(refresh);
            return;
        }
        Fetched result;
        try {
            result = fetch(session.get(), key);
        } catch (...) {
            result.stop_batch = true;
        }
        const std::lock_guard lock(work->mutex);
        if (!work->window) return;
        if (result.blocked) {
            work->blocked = true;
            work->pending.clear();
        }
        if (revision != work->revision) continue;
        if (result.stop_batch) work->pending.clear();
        if (!result.pixels.empty()) {
            if (work->results.tiles.size() == 48) work->results.tiles.erase(work->results.tiles.begin());
            work->results.tiles.push_back({key, std::move(result.pixels)});
            work->downloaded = true;
            PostMessageW(work->window, tiles_changed, 0, 0);
        }
    }
}

}
