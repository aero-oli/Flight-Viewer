#include "dataflash.h"
#include "tile_download.h"
#include "trajectory_camera.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using Microsoft::WRL::ComPtr;
using namespace D2D1;
namespace maps = flight::maps;

constexpr wchar_t app_name[] = L"ArduPilot Flight Viewer";
constexpr UINT load_finished = WM_APP + 1;
constexpr int open_id = 101, view_id = 102, fit_id = 103, flight_id = 104, map_id = 105, open_in_id = 106;
constexpr UINT_PTR map_timer = 1;

struct AnalysisTool {
    const wchar_t* label;
    std::array<const wchar_t*, 2> paths;
    const wchar_t* argument_prefix = L"";
};
constexpr AnalysisTool analysis_tools[]{
    {L"Mission Planner", {L"Mission Planner\\MissionPlanner.exe"}},
    {L"MAVExplorer", {L"MAVProxy\\MAVExplorer.exe"}},
    {L"PlotJuggler", {L"PlotJuggler4\\bin\\PlotJuggler4.exe", L"PlotJuggler\\plotjuggler.exe"}, L"-d "},
};
constexpr UINT web_viewer_item = ARRAYSIZE(analysis_tools) + 1;

struct Close { void operator()(void* handle) const { CloseHandle(handle); } };

size_t read_file(void* file, std::span<uint8_t> out) {
    DWORD read = 0;
    if (!ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr)) {
        throw std::runtime_error("ReadFile");
    }
    return read;
}

flight::Log load_log(const std::wstring& path, std::stop_token stop) {
    // Avoid shell namespaces, device paths and remote files. Parse a regular local disk stream.
    wchar_t volume[MAX_PATH]{};
    if (!GetVolumePathNameW(path.c_str(), volume, ARRAYSIZE(volume)) ||
        GetDriveTypeW(volume) == DRIVE_REMOTE) throw std::runtime_error("Local volume required");
    HANDLE raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_NO_RECALL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) throw std::runtime_error("CreateFile");
    std::unique_ptr<void, Close> file(raw);
    FILE_STANDARD_INFO info{};
    if (GetFileType(raw) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(raw, FileStandardInfo, &info, sizeof(info)) || info.Directory) {
        throw std::runtime_error("Regular file required");
    }
    return flight::parse(read_file, file.get(), stop);
}

std::wstring wide(const std::string& value) { return {value.begin(), value.end()}; }

std::wstring elapsed(double seconds) {
    const auto n = static_cast<unsigned>(std::llround(seconds));
    return std::format(L"{}:{:02}:{:02}", n / 3600, n / 60 % 60, n % 60);
}

std::wstring start_time(std::chrono::sys_seconds time) {
    using namespace std::chrono;
    const auto day = floor<days>(time);
    const year_month_day ymd{day};
    const hh_mm_ss clock{time - day};
    return std::format(L"{:04}-{:02}-{:02}  {:02}:{:02}:{:02} UTC", int(ymd.year()), unsigned(ymd.month()),
                       unsigned(ymd.day()), clock.hours().count(), clock.minutes().count(), clock.seconds().count());
}

using OverviewRows = std::vector<std::pair<std::wstring, std::wstring>>;

OverviewRows statistics(const flight::Log& log) {
    OverviewRows rows;
    const auto add = [&](std::wstring_view label, const std::wstring& value) {
        if (!value.empty()) rows.emplace_back(label, value);
    };
    if (log.damaged) add(L"Log status", L"Partial log");
    const auto measure = [&](std::wstring_view label, const std::optional<double>& value, std::wstring_view unit) {
        if (value) add(label, std::format(L"{:.1f} {}", *value, unit));
    };
    if (log.start_utc) add(L"Log start", start_time(*log.start_utc));
    add(L"Vehicle type", wide(log.vehicle));
    add(L"Firmware version", wide(log.firmware));
    add(L"Flight controller", wide(log.hardware));
    if (log.system_id) add(L"MAVLink system ID", std::to_wstring(*log.system_id));
    if (log.board_serial) add(L"Configured board serial", std::to_wstring(*log.board_serial));
    if (log.airborne) add(L"Flight duration", elapsed(*log.airborne));
    if (log.armed) add(L"Armed duration", elapsed(*log.armed));
    if (log.duration) add(L"Log duration", elapsed(*log.duration));
    if (log.flight_count) add(L"Flights", std::to_wstring(*log.flight_count));
    measure(L"Distance travelled", log.distance, L"m");
    measure(L"Max distance from home", log.from_home, L"m");
    measure(L"Max altitude above home", log.altitude, L"m");
    measure(L"Max ground speed", log.max_speed, L"m/s");
    measure(L"Average ground speed", log.average_speed, L"m/s");
    for (size_t i = 0; i < log.battery.size(); ++i) {
        if (log.battery[i]) measure(std::format(L"Battery {} consumed", i + 1), log.battery[i], L"mAh");
    }
    std::wstring modes;
    for (unsigned i = 0; i < log.modes.size(); ++i) {
        if (log.modes.test(i)) {
            if (!modes.empty()) modes += L", ";
            modes += flight::mode_name(log.vehicle, i);
        }
    }
    add(L"Flight modes used", modes);
    constexpr std::array fixes{L"No receiver", L"No fix", L"2D", L"3D", L"DGPS", L"RTK float",
        L"RTK fixed", L"Static", L"PPP"};
    if (log.fix && *log.fix < fixes.size()) add(L"Best GNSS fix", fixes[*log.fix]);
    if (rows.empty()) add(L"Flight statistics", L"Unavailable");
    return rows;
}

struct Viewer {
    HWND hwnd{}, open{}, view{}, fit{}, map_control{}, flight_select{}, open_in{}, info_title{}, info{};
    HFONT font{};
    UINT dpi = 96;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> surface;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> caption, central;
    flight::Log log, pending;
    std::wstring pending_path, status = L"Open an ArduPilot DataFlash log";
    std::filesystem::path tool_paths[ARRAYSIZE(analysis_tools)];
    std::jthread worker;
    std::unique_ptr<maps::Download> map_download;
    std::optional<maps::Projection> map_projection;
    std::vector<flight::Point> map_path;
    std::vector<maps::Key> map_view;
    std::map<maps::Key, ComPtr<ID2D1Bitmap>> map_bitmaps;
    RECT map_credit{};
    bool map_waiting = false, map_settled = false, thumbnail_requested = false;
    bool io_error = false, quiet = false;
    bool spatial = false, fitting = true, recenter = true, drag_shift = false;
    UINT drag_end = 0;
    flight::TrajectoryCamera camera;
    double zoom = 1, scale = 1;
    float min_height = 0, max_height = 0;
    POINT mouse{};
    RECT canvas{};
    size_t path_begin = 0, path_end = 0;

    ~Viewer() { if (font) DeleteObject(font); }

    int px(int dips) const { return MulDiv(dips, static_cast<int>(dpi), 96); }
    float dp(int pixels) const { return pixels * 96.0f / dpi; }

    void load(std::wstring path, bool silent = false) {
        if (worker.joinable()) return;
        clear_map();
        EnableWindow(map_control, FALSE);
        thumbnail_requested = false;
        log = {};
        path_begin = path_end = 0;
        quiet = silent;
        pending_path = std::move(path);
        pending = {};
        io_error = false;
        status = L"Reading flight log…";
        ListView_DeleteAllItems(info);
        ShowWindow(flight_select, SW_HIDE);
        EnableWindow(open, FALSE);
        EnableWindow(open_in, FALSE);
        EnableWindow(view, FALSE);
        EnableWindow(fit, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);
        try {
            worker = std::jthread([this](std::stop_token stop) {
                try {
                    pending = load_log(pending_path, stop);
                } catch (...) {
                    io_error = true;
                }
                if (!stop.stop_requested()) PostMessageW(hwnd, load_finished, 0, 0);
            });
        } catch (...) {
            io_error = true;
            completed();
        }
    }

    void completed() {
        if (worker.joinable()) worker.join();
        log = std::move(pending);
        if (!log.recognized && quiet && !io_error) {
            DestroyWindow(hwnd);
            return;
        }
        EnableWindow(open, TRUE);
        EnableWindow(open_in, log.recognized);
        if (!log.recognized) {
            status = io_error ? L"Could not read this file" : L"No ArduPilot DataFlash log detected";
        } else {
            auto title = pending_path.substr(pending_path.find_last_of(L"\\/") + 1) + L" — " + app_name;
            SetWindowTextW(hwnd, title.c_str());
            status = L"No usable position records";
            auto rows = statistics(log);
            for (auto& [label, value] : rows) {
                LVITEMW item{};
                item.mask = LVIF_TEXT;
                item.iItem = ListView_GetItemCount(info);
                item.pszText = label.data();
                const auto index = ListView_InsertItem(info, &item);
                if (index >= 0) ListView_SetItemText(info, index, 1, value.data());
            }
            size_overview_columns();
            setup_selection();
        }
        select_path();
    }

    void setup_selection() {
        SendMessageW(flight_select, CB_RESETCONTENT, 0, 0);
        if (log.flights.size() < 2 || !log.flight_count || log.path.empty()) return;
        SendMessageW(flight_select, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Complete log"));
        for (size_t i = 0; i < log.flights.size(); ++i) {
            const auto text = std::format(L"Flight {}", i + 1);
            SendMessageW(flight_select, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        }
        SendMessageW(flight_select, CB_SETCURSEL, 0, 0);
        ShowWindow(flight_select, SW_SHOW);
    }

    void select_path() {
        path_begin = 0;
        path_end = log.path.size();
        const auto selected = SendMessageW(flight_select, CB_GETCURSEL, 0, 0);
        if (IsWindowVisible(flight_select) && selected > 0 && static_cast<size_t>(selected) <= log.flights.size()) {
            const auto [first, last] = log.flights[static_cast<size_t>(selected - 1)];
            auto begin = std::ranges::lower_bound(log.path, first, {}, &flight::Point::time);
            auto end = std::ranges::upper_bound(log.path, last, {}, &flight::Point::time);
            path_begin = static_cast<size_t>(begin - log.path.begin());
            path_end = static_cast<size_t>(end - log.path.begin());
        }
        if (path_begin == path_end && log.recognized) status = L"No usable positions in this interval";
        const auto path = points();
        min_height = INFINITY;
        max_height = -INFINITY;
        for (const auto& point : path) {
            if (!std::isfinite(point.height)) continue;
            min_height = std::min(min_height, point.height);
            max_height = std::max(max_height, point.height);
        }
        if (spatial && !has_height()) {
            spatial = false;
            camera.reset(false);
        }
        EnableWindow(view, has_height() && !path.empty());
        EnableWindow(fit, !path.empty());
        EnableWindow(map_control, log.path_origin && !path.empty() &&
            std::abs(log.path_origin->latitude) < maps::latitude_limit);
        SetWindowTextW(view, spatial ? L"Show &2D" : L"Show &3D");
        reset_fit();
    }

    std::span<const flight::Point> points() const {
        return std::span(map_projection ? map_path : log.path).subspan(path_begin, path_end - path_begin);
    }

    void clear_map() {
        KillTimer(hwnd, map_timer);
        if (map_download) map_download->request({});
        map_projection.reset();
        map_path.clear();
        map_view.clear();
        map_bitmaps.clear();
        map_credit = {};
        SendMessageW(map_control, BM_SETCHECK, BST_UNCHECKED, 0);
    }

    void toggle_map() {
        if (SendMessageW(map_control, BM_GETCHECK, 0, 0) != BST_CHECKED || !log.path_origin || points().empty()) {
            clear_map();
        } else {
            if (!map_download) map_download = std::make_unique<maps::Download>(hwnd);
            map_projection.emplace(*log.path_origin);
            map_path = log.path;
            for (auto& point : map_path) point.north = static_cast<float>(map_projection->north(point.north));
        }
        reset_fit();
    }

    void request_tiles() {
        KillTimer(hwnd, map_timer);
        if (!map_projection) return;
        map_waiting = false;
        std::vector<maps::Key> missing;
        for (const auto key : map_view) {
            if (!map_bitmaps.contains(key)) missing.push_back(key);
        }
        map_settled = missing.empty();
        if (!missing.empty()) map_download->request(std::move(missing), thumbnail_requested ? L"" : pending_path);
        else InvalidateRect(hwnd, &canvas, FALSE);
    }

    void accept_tiles() {
        if (!map_download) return;
        auto reply = map_download->take();
        if (!map_projection || !surface) return;
        const D2D1_SIZE_U bitmap_size{maps::tile_size, maps::tile_size};
        const auto format = BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        for (const auto& tile : reply.tiles) {
            if (std::ranges::find(map_view, tile.key) == map_view.end()) continue;
            ComPtr<ID2D1Bitmap> bitmap;
            if (SUCCEEDED(surface->CreateBitmap(bitmap_size, tile.pixels.data(), maps::tile_size * 4, format, &bitmap))) {
                map_bitmaps[tile.key] = std::move(bitmap);
            }
        }
        if (reply.settled && !map_waiting) {
            map_settled = true;
            thumbnail_requested |= !map_bitmaps.empty();
        }
        InvalidateRect(hwnd, &canvas, FALSE);
    }

    bool has_height() const { return std::isfinite(min_height); }

    void reset_fit() {
        zoom = 1;
        camera.center = {};
        fitting = recenter = true;
        InvalidateRect(hwnd, &canvas, FALSE);
    }

    void choose() {
        if (worker.joinable()) return;
        wchar_t file[32768]{};
        OPENFILENAMEW dialog{sizeof(dialog)};
        dialog.hwndOwner = hwnd;
        dialog.lpstrFilter = L"DataFlash logs (*.bin)\0*.bin\0All files\0*.*\0";
        dialog.lpstrFile = file;
        dialog.nMaxFile = ARRAYSIZE(file);
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
        if (GetOpenFileNameW(&dialog)) load(file);
    }

    void launch_tool(UINT item) {
        if (!log.recognized) return;
        SHELLEXECUTEINFOW launch{sizeof(launch)};
        launch.fMask = SEE_MASK_FLAG_NO_UI;
        launch.hwnd = hwnd;
        launch.lpVerb = L"open";
        launch.nShow = SW_SHOWNORMAL;
        if (item == web_viewer_item) {
            launch.lpFile = L"https://plot.ardupilot.org/";
            if (!ShellExecuteExW(&launch)) {
                MessageBoxW(hwnd, L"Could not open UAV LogViewer in your browser.", app_name, MB_ICONERROR);
            }
            return;
        }

        std::error_code error;
        const auto path = std::filesystem::absolute(pending_path, error);
        if (error || !std::filesystem::is_regular_file(path, error)) {
            MessageBoxW(hwnd, L"Could not find the current flight log.", app_name, MB_ICONERROR);
            return;
        }
        const auto& tool = analysis_tools[item - 1];
        auto& executable = tool_paths[item - 1];
        if (!std::filesystem::is_regular_file(executable, error)) {
            executable.clear();
            for (const auto* folder : {&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86}) {
                PWSTR root = nullptr;
                const auto result = SHGetKnownFolderPath(*folder, 0, nullptr, &root);
                std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> directory(root, CoTaskMemFree);
                if (FAILED(result)) continue;
                for (const auto* relative : tool.paths) {
                    if (!relative) break;
                    auto candidate = std::filesystem::path(directory.get()) / relative;
                    if (std::filesystem::is_regular_file(candidate, error)) {
                        executable = std::move(candidate);
                        break;
                    }
                }
                if (!executable.empty()) break;
            }
        }
        if (executable.empty()) {
            wchar_t file[32768]{};
            const auto title = std::format(L"Locate the {} executable", tool.label);
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner = hwnd;
            dialog.lpstrTitle = title.c_str();
            dialog.lpstrFilter = L"Applications (*.exe)\0*.exe\0";
            dialog.lpstrFile = file;
            dialog.nMaxFile = ARRAYSIZE(file);
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
            if (!GetOpenFileNameW(&dialog)) return;
            if (!std::ranges::any_of(tool.paths, [&](const wchar_t* relative) {
                return relative && _wcsicmp(file + dialog.nFileOffset, std::filesystem::path(relative).filename().c_str()) == 0;
            })) {
                MessageBoxW(hwnd, title.c_str(), app_name, MB_ICONERROR);
                return;
            }
            executable = file;
        }
        const auto argument = std::format(L"{}\"{}\"", tool.argument_prefix, path.native());
        const auto directory = executable.parent_path();
        launch.lpFile = executable.c_str();
        launch.lpParameters = argument.c_str();
        launch.lpDirectory = directory.c_str();
        if (!ShellExecuteExW(&launch)) {
            const auto message = std::format(L"Could not start {}.", tool.label);
            MessageBoxW(hwnd, message.c_str(), app_name, MB_ICONERROR);
        }
    }

    void show_open_in() {
        if (!log.recognized) return;
        const auto menu = CreatePopupMenu();
        if (!menu) return;
        for (UINT i = 0; i < ARRAYSIZE(analysis_tools); ++i) {
            AppendMenuW(menu, MF_STRING, i + 1, analysis_tools[i].label);
        }
        AppendMenuW(menu, MF_STRING, web_viewer_item, L"UAV LogViewer (select file in browser)");
        RECT button{};
        GetWindowRect(open_in, &button);
        const auto item = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN,
                                         button.right, button.bottom, 0, hwnd, nullptr);
        DestroyMenu(menu);
        if (item) launch_tool(item);
    }

    void size_overview_columns() {
        RECT table{};
        GetClientRect(info, &table);
        const auto available = std::max(0L, table.right);
        const auto label_width = available * 47 / 100;
        ListView_SetColumnWidth(info, 0, label_width);
        ListView_SetColumnWidth(info, 1, available - label_width);
    }

    void layout() {
        RECT client{};
        GetClientRect(hwnd, &client);
        const int gap = px(14), left = gap, toolbar = px(50);
        const int width = client.right, height = client.bottom;
        const int right = std::clamp(width / 3, px(218), px(310));
        const int split = width - right - gap;
        MoveWindow(open, left, px(11), px(108), px(28), TRUE);
        MoveWindow(view, left + px(116), px(11), px(82), px(28), TRUE);
        MoveWindow(fit, left + px(206), px(11), px(65), px(28), TRUE);
        MoveWindow(map_control, left + px(282), px(11), px(108), px(28), TRUE);
        MoveWindow(flight_select, left + px(392), px(11), px(133), px(240), TRUE);
        MoveWindow(open_in, width - gap - px(108), px(11), px(108), px(28), TRUE);
        canvas = {left, toolbar, split - gap, height - gap};
        MoveWindow(info_title, split, toolbar, right, px(23), TRUE);
        MoveWindow(info, split, toolbar + px(25), right, std::max(0, height - toolbar - px(40)), TRUE);
        size_overview_columns();
        if (surface && width > 0 && height > 0) {
            if (FAILED(surface->Resize(SizeU(width, height)))) drop_surface();
        }
        fitting = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void update_font() {
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
        HFONT updated = CreateFontIndirectW(&metrics.lfMessageFont);
        if (!updated) return;
        for (auto control : {open, view, fit, map_control, flight_select, open_in, info_title, info}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(updated), TRUE);
        }
        if (font) DeleteObject(font);
        font = updated;
    }

    void create_controls() {
        const auto control = [&](const wchar_t* cls, const wchar_t* name, DWORD style, int id = 0) {
            return CreateWindowExW(0, cls, name, WS_CHILD | style, 0, 0, 0, 0, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        };
        open = control(L"BUTTON", L"&Open log…", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, open_id);
        view = control(L"BUTTON", L"Show &3D", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, view_id);
        fit = control(L"BUTTON", L"&Fit", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, fit_id);
        map_control = control(L"BUTTON", L"Online &map", WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | WS_DISABLED, map_id);
        flight_select = control(L"COMBOBOX", L"Trajectory", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, flight_id);
        open_in = control(L"BUTTON", L"Open &in", WS_VISIBLE | WS_TABSTOP | BS_SPLITBUTTON | WS_DISABLED, open_in_id);
        info_title = control(L"STATIC", L"Flight overview", WS_VISIBLE);
        info = control(WC_LISTVIEWW, L"Flight overview", WS_VISIBLE | WS_TABSTOP | WS_BORDER |
                       LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER);
        ListView_SetExtendedListViewStyle(info, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_LABELTIP | LVS_EX_DOUBLEBUFFER);
        wchar_t field_header[] = L"Field", value_header[] = L"Value";
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT;
        column.pszText = field_header;
        ListView_InsertColumn(info, 0, &column);
        column.pszText = value_header;
        ListView_InsertColumn(info, 1, &column);
        update_font();
        DragAcceptFiles(hwnd, TRUE);
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
        ComPtr<IDWriteFactory> dw;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                        reinterpret_cast<IUnknown**>(dw.GetAddressOf())))) {
            dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 12, L"", caption.GetAddressOf());
            dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 16, L"", central.GetAddressOf());
            if (central) {
                central->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                central->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    flight::CameraPoint project(const flight::Point& p) const {
        return camera.project({p.east, p.north, std::isfinite(p.height) ? p.height : 0.0f});
    }

    void fit_camera(const D2D1_RECT_F& area) {
        const auto path = points();
        if (path.empty()) return;
        const auto first = project(path.front());
        double left = first.x, right = first.x, top = first.y, bottom = first.y;
        double front = first.z, back = first.z;
        for (const auto& p : path) {
            const auto v = project(p);
            left = std::min(left, v.x);
            right = std::max(right, v.x);
            top = std::min(top, v.y);
            bottom = std::max(bottom, v.y);
            front = std::min(front, v.z);
            back = std::max(back, v.z);
        }
        if (recenter) camera.move((left + right) * 0.5, (top + bottom) * 0.5, (front + back) * 0.5);
        scale = std::min((area.right - area.left - 74) / std::max(8.0, right - left),
                         (area.bottom - area.top - 90) / std::max(8.0, bottom - top));
        scale = std::max(1e-7, scale);
        fitting = recenter = false;
    }

    void label(const wchar_t* text, D2D1_RECT_F box, IDWriteTextFormat* format) {
        if (format) surface->DrawText(text, static_cast<UINT32>(wcslen(text)), format, box, brush.Get(),
                                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    std::optional<maps::Bounds> ground_bounds(D2D1_RECT_F area, double ratio, double center_x, double center_y) const {
        if (!camera.ground_visible()) return std::nullopt;
        const auto ground = [&](float sx, float sy) {
            return camera.ground((sx - center_x) / ratio, (sy - center_y) / ratio);
        };
        const auto [first_x, first_y] = ground(area.left, area.top);
        maps::Bounds bounds{first_x, first_y, first_x, first_y};
        for (const auto& [x, y] : {ground(area.right, area.top), ground(area.left, area.bottom), ground(area.right, area.bottom)}) {
            bounds.west = std::min(bounds.west, x);
            bounds.east = std::max(bounds.east, x);
            bounds.south = std::min(bounds.south, y);
            bounds.north = std::max(bounds.north, y);
        }
        return bounds;
    }

    template<class Screen>
    bool draw_map(D2D1_RECT_F area, double ratio, const std::optional<maps::Bounds>& bounds, const Screen& screen) {
        std::vector<maps::Tile> tiles;
        if (bounds) {
            for (int z = maps::zoom_at(*map_projection, ratio * dpi / 96); z >= 0 && tiles.empty(); --z) {
                tiles = maps::cover(*map_projection, *bounds, z, 48);
            }
        }
        std::vector<maps::Key> visible;
        bool drawn = false;
        for (const auto& tile : tiles) {
            const auto to_screen = [&](double east, double north) { return screen(camera.project({east, north, 0})); };
            const auto [west, south, east, north] = tile.bounds;
            const auto tl = to_screen(west, north), tr = to_screen(east, north);
            const auto bl = to_screen(west, south), br = to_screen(east, south);
            if (std::max({tl.x, tr.x, bl.x, br.x}) <= area.left || std::min({tl.x, tr.x, bl.x, br.x}) >= area.right ||
                std::max({tl.y, tr.y, bl.y, br.y}) <= area.top || std::min({tl.y, tr.y, bl.y, br.y}) >= area.bottom) continue;
            if (std::ranges::find(visible, tile.key) == visible.end()) visible.push_back(tile.key);
            const auto found = map_bitmaps.find(tile.key);
            if (found == map_bitmaps.end()) continue;
            constexpr float side = maps::tile_size;
            surface->SetTransform(Matrix3x2F((tr.x - tl.x) / side, (tr.y - tl.y) / side,
                (bl.x - tl.x) / side, (bl.y - tl.y) / side, tl.x, tl.y));
            surface->DrawBitmap(found->second.Get(), RectF(0, 0, side, side), 0.80f);
            surface->SetTransform(Matrix3x2F::Identity());
            drawn = true;
        }
        if (visible != map_view) {
            map_view = std::move(visible);
            map_download->request({});
            std::erase_if(map_bitmaps, [&](const auto& pair) { return std::ranges::find(map_view, pair.first) == map_view.end(); });
            map_waiting = true;
            map_settled = false;
            SetTimer(hwnd, map_timer, 180, nullptr);
        }
        return drawn;
    }

    void plot(const D2D1_RECT_F& area) {
        const auto path = points();
        if (path.empty()) {
            brush->SetColor(ColorF(0x384856));
            label(status.c_str(), area, central.Get());
            return;
        }
        if (fitting) fit_camera(area);
        const double ratio = scale * zoom;
        const double center_x = (area.left + area.right) * 0.5;
        const double center_y = (area.top + area.bottom) * 0.5;
        const auto screen = [&](flight::CameraPoint p) {
            const auto to_float = [](double value) {
                constexpr double limit = 1.0 / std::numeric_limits<float>::epsilon();
                return static_cast<float>(std::clamp(value, -limit, limit));
            };
            return Point2F(to_float(center_x + p.x * ratio), to_float(center_y + p.y * ratio));
        };

        // Small, scale-dependent grid in the horizontal plane.
        const double target = 72 / ratio;
        const double power = std::pow(10.0, std::floor(std::log10(target)));
        const double step = (target / power > 5 ? 10 : target / power > 2 ? 5 : 2) * power;
        const auto bounds = ground_bounds(area, ratio, center_x, center_y);
        if (bounds) {
            const auto [west, south, east, north] = *bounds;
            constexpr double max_lines = 96;
            const double grid_step = step * std::max(1.0, std::ceil(std::max(east - west, north - south) / (max_lines * step)));
            const double origin_e = path.front().east, origin_n = path.front().north;
            const double first_e = origin_e + std::ceil((west - origin_e) / grid_step) * grid_step;
            const double first_n = origin_n + std::ceil((south - origin_n) / grid_step) * grid_step;
            const auto grid = [&](double e, double n) { return screen(camera.project({e, n, 0})); };
            const auto columns = static_cast<int>(std::clamp(std::floor((east - first_e) / grid_step) + 1, 0.0, max_lines));
            const auto rows = static_cast<int>(std::clamp(std::floor((north - first_n) / grid_step) + 1, 0.0, max_lines));
            brush->SetColor(ColorF(0xdbe5ec));
            for (int i = 0; i < columns; ++i) {
                const double e = first_e + i * grid_step;
                surface->DrawLine(grid(e, south), grid(e, north), brush.Get());
            }
            for (int i = 0; i < rows; ++i) {
                const double n = first_n + i * grid_step;
                surface->DrawLine(grid(west, n), grid(east, n), brush.Get());
            }
        }
        const bool map_drawn = map_projection && draw_map(area, ratio, bounds, screen);
        auto previous = screen(project(path.front()));
        for (size_t i = 1; i < path.size(); ++i) {
            const auto& point = path[i];
            const auto pos = screen(project(point));
            if (!point.starts_segment && (!spatial || (std::isfinite(point.height) && std::isfinite(path[i - 1].height)))) {
                ColorF color(0x26648f);
                if (std::isfinite(point.height) && max_height > min_height) {
                    const float t = std::clamp((point.height - min_height) / (max_height - min_height), 0.0f, 1.0f);
                    color = ColorF(0.10f + 0.80f * t, 0.36f + 0.12f * t, 0.66f - 0.52f * t);
                }
                brush->SetColor(color);
                surface->DrawLine(previous, pos, brush.Get(), 2.5f);
            }
            previous = pos;
        }
        const auto mark = [&](const flight::Point& point, UINT color, const wchar_t* name, float label_offset) {
            if (spatial && !std::isfinite(point.height)) return;
            const auto p = screen(project(point));
            brush->SetColor(ColorF(ColorF::White));
            surface->FillEllipse(Ellipse(p, 6, 6), brush.Get());
            brush->SetColor(ColorF(color));
            surface->FillEllipse(Ellipse(p, 4, 4), brush.Get());
            label(name, RectF(p.x + 8, p.y + label_offset, p.x + 65, p.y + label_offset + 20), caption.Get());
        };
        mark(path.front(), 0x147958, L"Start", -22);
        if (path.size() > 1) mark(path.back(), 0xa1373f, L"End", 2);

        brush->SetColor(ColorF(0x3d5363));
        const float sy = area.bottom - 24;
        const float sx = area.left + 13;
        const auto length = static_cast<float>(step * ratio);
        surface->DrawLine(Point2F(sx, sy), Point2F(sx + length, sy), brush.Get(), 1.6f);
        for (const float end : {sx, sx + length}) {
            surface->DrawLine(Point2F(end, sy - 4), Point2F(end, sy + 4), brush.Get(), 1.6f);
        }
        const auto units = step >= 1000 ? std::format(L"{:g} km", step / 1000) : std::format(L"{:g} m", step);
        label(units.c_str(), RectF(sx, sy - 20, sx + 130, sy - 2), caption.Get());
        const auto instructions = spatial ? L"Drag to pan  ·  Wheel to zoom  ·  Right-drag to orbit"
                                          : L"North up  ·  Drag to pan  ·  Wheel to zoom";
        label(instructions, RectF(sx, area.top + 9, area.right - 8, area.top + 28), caption.Get());
        if (spatial) {
            label(L"Shift+drag to move up/down  ·  Shift+right-drag to roll",
                  RectF(sx, area.top + 28, area.right - 8, area.top + 47), caption.Get());
        }
        map_credit = {};
        if (map_drawn) {
            const auto box = RectF(std::max(area.left, area.right - 177), area.bottom - 22, area.right, area.bottom);
            brush->SetColor(ColorF(0xffffff, 0.94f));
            surface->FillRectangle(box, brush.Get());
            brush->SetColor(ColorF(0x23425c));
            label(maps::credit, RectF(box.left + 4, box.top + 3, box.right, box.bottom), caption.Get());
            const auto to_px = [&](float v) { return static_cast<LONG>(std::lround(v * dpi / 96)); };
            map_credit = {to_px(box.left), to_px(box.top), to_px(box.right), to_px(box.bottom)};
        } else if (map_projection && bounds) {
            const float top = area.top + (spatial ? 47 : 28);
            label(map_settled || map_view.empty() ? L"Map background unavailable" : L"Loading map background…",
                  RectF(sx, top, area.right - 8, top + 20), caption.Get());
        }
    }

    void drop_surface() {
        map_bitmaps.clear();
        map_view.clear();
        brush.Reset();
        surface.Reset();
    }

    void paint() {
        PAINTSTRUCT painting{};
        const auto dc = BeginPaint(hwnd, &painting);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        if (!surface && factory && rect.right > 0 && rect.bottom > 0) {
            factory->CreateHwndRenderTarget(RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                PixelFormat(), static_cast<float>(dpi), static_cast<float>(dpi)),
                HwndRenderTargetProperties(hwnd, SizeU(rect.right, rect.bottom)), surface.GetAddressOf());
            if (surface) surface->CreateSolidColorBrush(ColorF(ColorF::Black), brush.GetAddressOf());
        }
        if (surface && brush) {
            const auto area = RectF(dp(canvas.left), dp(canvas.top), dp(canvas.right), dp(canvas.bottom));
            surface->BeginDraw();
            surface->Clear(ColorF(0xf7f8fa));
            surface->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
            brush->SetColor(ColorF(0xf2f7fa));
            surface->FillRectangle(area, brush.Get());
            if (area.right - area.left > 76 && area.bottom - area.top > 92) plot(area);
            surface->PopAxisAlignedClip();
            brush->SetColor(ColorF(0xc7d2db));
            surface->DrawRectangle(area, brush.Get());
            if (FAILED(surface->EndDraw())) {
                drop_surface();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else {
            FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
            const wchar_t message[] = L"The trajectory renderer is unavailable.";
            TextOutW(dc, canvas.left + px(12), canvas.top + px(12), message, ARRAYSIZE(message) - 1);
        }
        EndPaint(hwnd, &painting);
    }

    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case WM_CREATE:
            dpi = GetDpiForWindow(hwnd);
            create_controls();
            return 0;
        case WM_SIZE: layout(); return 0;
        case WM_DPICHANGED: {
            dpi = HIWORD(w);
            const auto& r = *reinterpret_cast<const RECT*>(l);
            if (surface) surface->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
            update_font();
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(l);
            const auto monitor_dpi = GetDpiForWindow(hwnd);
            limits->ptMinTrackSize = {MulDiv(690, monitor_dpi, 96), MulDiv(380, monitor_dpi, 96)};
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(w) == open_id) choose();
            if (LOWORD(w) == open_in_id && HIWORD(w) == BN_CLICKED) show_open_in();
            if (LOWORD(w) == view_id && has_height()) {
                spatial = !spatial;
                camera.reset(spatial);
                SetWindowTextW(view, spatial ? L"Show &2D" : L"Show &3D");
                reset_fit();
            }
            if (LOWORD(w) == fit_id) {
                camera.reset(spatial);
                reset_fit();
            }
            if (LOWORD(w) == map_id && HIWORD(w) == BN_CLICKED) toggle_map();
            if (LOWORD(w) == flight_id && HIWORD(w) == CBN_SELCHANGE) select_path();
            return 0;
        case WM_NOTIFY:
            if (const auto* header = reinterpret_cast<const NMHDR*>(l);
                header->hwndFrom == open_in && header->code == BCN_DROPDOWN) {
                show_open_in();
                return 0;
            }
            return DefWindowProcW(hwnd, msg, w, l);
        case WM_DROPFILES: {
            const auto drop = reinterpret_cast<HDROP>(w);
            const auto length = DragQueryFileW(drop, 0, nullptr, 0);
            std::wstring path(length + 1, L'\0');
            const auto copied = DragQueryFileW(drop, 0, path.data(), length + 1);
            DragFinish(drop);
            if (copied) {
                path.resize(copied);
                load(std::move(path));
            }
            return 0;
        }
        case load_finished: completed(); return 0;
        case maps::tiles_changed: accept_tiles(); return 0;
        case WM_TIMER:
            if (w == map_timer && !drag_end) request_tiles();
            return 0;
        case WM_PAINT: paint(); return 0;
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: {
            if (drag_end) return 0;
            const POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (msg == WM_LBUTTONDOWN && PtInRect(&map_credit, p)) {
                ShellExecuteW(hwnd, L"open", maps::copyright_url, nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            if (PtInRect(&canvas, p) && !points().empty()) {
                drag_end = msg == WM_RBUTTONDOWN ? WM_RBUTTONUP : WM_LBUTTONUP;
                drag_shift = spatial && (w & MK_SHIFT);
                mouse = p;
                SetCapture(hwnd);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (drag_end) {
                const POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                const float dx = dp(p.x - mouse.x), dy = dp(p.y - mouse.y);
                const double ratio = scale * zoom;
                if (spatial && drag_end == WM_RBUTTONUP) {
                    if (drag_shift) camera.roll(dx * 0.009);
                    else {
                        camera.yaw(dx * 0.009);
                        camera.pitch(dy * 0.008);
                    }
                } else if (drag_shift) {
                    camera.center.z -= dy / ratio;
                } else {
                    camera.move(-dx / ratio, -dy / ratio);
                }
                mouse = p;
                InvalidateRect(hwnd, &canvas, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: if (msg == drag_end) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: drag_end = 0; return 0;
        case WM_MOUSEWHEEL: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd, &p);
            if (PtInRect(&canvas, p) && !points().empty()) {
                const double factor = std::pow(1.2, GET_WHEEL_DELTA_WPARAM(w) / 120.0);
                const double next = zoom * factor;
                const double ratio = scale * next;
                // Protect the renderer at the edges of its numeric range, independent of tile zoom.
                if (ratio < std::numeric_limits<float>::min() || ratio > std::numeric_limits<float>::max()) return 0;
                const auto offset = (factor - 1.0) / ratio;
                const int dx = 2 * p.x - canvas.left - canvas.right;
                const int dy = 2 * p.y - canvas.top - canvas.bottom;
                camera.move(dp(dx) * 0.5 * offset, dp(dy) * 0.5 * offset);
                zoom = next;
                InvalidateRect(hwnd, &canvas, FALSE);
            }
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, map_timer);
            map_download.reset();
            if (worker.joinable()) {
                worker.request_stop();
                CancelSynchronousIo(worker.native_handle());
                worker.join();
            }
            PostQuitMessage(0);
            return 0;
        default: return DefWindowProcW(hwnd, msg, w, l);
        }
    }
};

LRESULT CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        const auto cs = reinterpret_cast<CREATESTRUCTW*>(l);
        const auto viewer = static_cast<Viewer*>(cs->lpCreateParams);
        viewer->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(viewer));
    }
    const auto viewer = reinterpret_cast<Viewer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    try {
        if (viewer) return viewer->message(msg, w, l);
    } catch (...) {
        if (msg == WM_CREATE) return -1;
        if (msg != WM_DESTROY) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 1;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    Viewer viewer;
    const auto icon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    WNDCLASSW wc{CS_HREDRAW | CS_VREDRAW, dispatch, 0, 0, instance, icon, LoadCursorW(nullptr, IDC_ARROW),
                 nullptr, nullptr, L"FlightViewerWindow"};
    if (!RegisterClassW(&wc)) return 1;
    const auto hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, app_name,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(915, GetDpiForSystem(), 96), MulDiv(615, GetDpiForSystem(), 96), nullptr, nullptr, instance, &viewer);
    if (!hwnd) return 1;

    int count = 0;
    if (auto args = CommandLineToArgvW(GetCommandLineW(), &count)) {
        if (count == 3 && std::wstring_view(args[1]) == L"--shell") viewer.load(args[2], true);
        else if (count == 2) viewer.load(args[1]);
        LocalFree(args);
    }
    if (!viewer.quiet) ShowWindow(hwnd, show);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == load_finished && viewer.quiet && IsWindow(hwnd)) {
            DispatchMessageW(&msg);
            if (IsWindow(hwnd)) ShowWindow(hwnd, show);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == 'O' && GetKeyState(VK_CONTROL) < 0) {
            viewer.choose();
            continue;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return static_cast<int>(msg.wParam);
}
