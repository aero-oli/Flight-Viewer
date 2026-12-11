#include "dataflash.h"
#include "map_tiles.h"
#include "trajectory_camera.h"

#include <windows.h>
#include "properties.h"
#include <propsys.h>
#include <propkey.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <psapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>
#include <stdexcept>

namespace {
using namespace flight;
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class T> void append(Bytes& bytes, T value) {
    const auto* data = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), data, data + sizeof(value));
}

void field(Bytes& out, std::string_view value, size_t width) {
    require(value.size() <= width, "fixture field overflow");
    out.insert(out.end(), value.begin(), value.end());
    out.resize(out.size() + width - value.size(), 0);
}

void fmt(Bytes& out, uint8_t id, uint8_t size, std::string_view name, std::string_view format, std::string_view fields) {
    out.insert(out.end(), {0xa3, 0x95, 0x80, id, size});
    field(out, name, 4);
    field(out, format, 16);
    field(out, fields, 64);
}

template<class... T> void record(Bytes& out, uint8_t id, uint64_t time, T... fields) {
    out.insert(out.end(), {0xa3, 0x95, id});
    append(out, time * 1000000);
    (append(out, fields), ...);
}

Bytes fixture() {
    Bytes out;
    fmt(out, 128, 89, "FMT", "BBnNZ", "Type,Length,Name,Format,Columns");
    fmt(out, 201, 75, "MSG", "QZ", "TimeUS,Message");
    fmt(out, 56, 31, "POS", "QLLfff", "TimeUS,Lat,Lng,Alt,RelHomeAlt,RelOriginAlt");
    fmt(out, 51, 51, "GPS", "QBBIHBcLLeffffB", "TimeUS,I,Status,GMS,GWk,NSats,HDop,Lat,Lng,Alt,Spd,GCrs,VZ,Yaw,U");
    fmt(out, 77, 24, "ORGN", "QBLLe", "TimeUS,Type,Lat,Lng,Alt");
    fmt(out, 78, 12, "EV", "QB", "TimeUS,Id");
    fmt(out, 79, 18, "ARM", "QBIBB", "TimeUS,ArmState,ArmChecks,Forced,Method");
    fmt(out, 80, 16, "BAT", "QBf", "TimeUS,Inst,CurrTot");
    fmt(out, 81, 13, "MODE", "QMB", "TimeUS,Mode,ModeNum");
    fmt(out, 82, 75, "SENS", "Qa", "TimeUS,Data");
    fmt(out, 83, 35, "PARM", "QNff", "TimeUS,Name,Value,Default");
    record(out, 201, 1);
    field(out, "ArduCopter V4.6.0 synthetic", 64);
    record(out, 201, 1);
    field(out, "TEST-BOARD 00000000 11111111 22222222", 64);
    const auto parameter = [&](std::string_view name, float value) {
        record(out, 83, 1);
        field(out, name, 16);
        append(out, value);
        append(out, 0.0f);
    };
    parameter("SYSID_THISMAV", 41);
    parameter("MAV_SYSID", 42);
    parameter("MAV_SYSID", 43);
    parameter("BRD_SERIAL_NUM", -123456);
    constexpr int32_t lat = 123000000, lon = 456000000;
    record(out, 77, 1, uint8_t{1}, lat, lon, int32_t{10000});
    record(out, 79, 2, uint8_t{1}, uint32_t{0}, uint8_t{0}, uint8_t{0});
    record(out, 78, 3, uint8_t{28});
    record(out, 81, 3, uint8_t{3}, uint8_t{3});
    for (uint64_t time = 3; time <= 6; ++time) {
        const auto step = static_cast<int32_t>(time - 3);
        const auto east = step >= 2 ? 900 : 0;
        const auto north = (step == 2 ? 1 : step > 2 ? 2 : step) * 900;
        record(out, 56, time, lat + north, lon + east, 112.0f, 10.0f + step, 90.0f);
        record(out, 51, time, uint8_t{0}, uint8_t{3}, static_cast<uint32_t>(100000 + time * 1000),
            uint16_t{2300}, uint8_t{12}, int16_t{100}, lat + step * 900, lon, int32_t{11300}, 2.0f + step,
            0.0f, 0.0f, 0.0f, uint8_t{1});
        record(out, 51, time, uint8_t{1}, uint8_t{6}, static_cast<uint32_t>(100000 + time * 1000),
            uint16_t{2300}, uint8_t{15}, int16_t{80}, lat, lon, int32_t{15000}, 200.0f,
            0.0f, 0.0f, 0.0f, uint8_t{0});
        record(out, 80, time, uint8_t{0}, 80.0f + 5 * step);
        record(out, 80, time, uint8_t{1}, 600.0f + 13 * step);
    }
    record(out, 78, 7, uint8_t{18});
    record(out, 79, 8, uint8_t{0}, uint32_t{0}, uint8_t{0}, uint8_t{0});
    return out;
}

struct Reader {
    std::span<const uint8_t> bytes;
    size_t read = 0;
    static size_t next(void* ctx, std::span<uint8_t> out) {
        auto& self = *static_cast<Reader*>(ctx);
        const auto count = std::min(out.size(), self.bytes.size() - self.read);
        std::copy_n(self.bytes.begin() + self.read, count, out.begin());
        self.read += count;
        return count;
    }
};

Log from_file(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    require(stream.is_open(), "open benchmark sample");
    return flight::parse([](void* ctx, std::span<uint8_t> out) {
        auto& file = *static_cast<std::ifstream*>(ctx);
        file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        require(!file.bad(), "read benchmark sample");
        return static_cast<size_t>(file.gcount());
    }, &stream);
}

void close_to(std::optional<double> result, double value, double tolerance, const char* message) {
    require(result && std::abs(*result - value) <= tolerance, message);
}

void parser_tests(const Bytes& sample) {
    Reader reader{sample};
    const auto log = flight::parse(Reader::next, &reader);
    require(log.recognized && !log.damaged, "valid DataFlash recognition");
    require(log.path_origin && std::abs(log.path_origin->latitude - 12.3) < 0.0000001 &&
            std::abs(log.path_origin->longitude - 45.6) < 0.0000001, "geographic map origin");
    require(log.vehicle == "Copter" && log.firmware.starts_with("ArduCopter V4.6") &&
            log.hardware == "TEST-BOARD", "identity metadata");
    require(log.system_id == 42u && log.board_serial == -123456, "system ID aliases and signed board serial");
    using namespace std::chrono;
    require(log.start_utc && *log.start_utc == sys_days(year{2024}/2/4) + seconds(83), "GPS to UTC and boot offset");
    close_to(log.duration, 7, 0.000001, "log duration");
    close_to(log.armed, 6, 0.000001, "armed duration");
    close_to(log.airborne, 4, 0.000001, "airborne duration");
    require(log.flight_count == 1u && log.flights.size() == 1 && log.modes.test(3), "flight segments and modes");
    close_to(log.distance, 29.8, 0.1, "trajectory distance");
    close_to(log.from_home, 22.3, 0.1, "home distance");
    close_to(log.altitude, 13, 0.001, "height above home");
    close_to(log.average_speed, 3.5, 0.001, "mean speed of used GNSS");
    close_to(log.max_speed, 5, 0.001, "max speed of used GNSS");
    close_to(log.battery[0], 15, 0.001, "primary battery mAh");
    close_to(log.battery[1], 39, 0.001, "secondary battery mAh");
    require(log.fix == 6u && log.path.size() == 4, "best GNSS and compact trajectory");
    const auto prefix = inspect(sample, false);
    require(prefix.recognized && prefix.vehicle == "Copter" && prefix.system_id == 42u && prefix.path.empty() &&
            !prefix.duration && !prefix.distance && !prefix.battery[0], "prefix-only metadata");

    Bytes ordinary(probe_bytes * 3);
    std::mt19937 random(88121);
    std::ranges::generate(ordinary, [&] { return static_cast<uint8_t>(random()); });
    std::copy_n(sample.begin(), 89, ordinary.begin());
    Reader bin{ordinary};
    require(!flight::parse(Reader::next, &bin).recognized && bin.read == probe_bytes, "bounded generic BIN rejection");

    Bytes damaged(sample);
    damaged.insert(damaged.begin() + 890, {0xa3, 0x95, 0x41, 0x00});
    damaged.resize(damaged.size() - 4);
    Reader partial{damaged};
    const auto recovered = flight::parse(Reader::next, &partial);
    require(recovered.recognized && recovered.damaged && recovered.path.size() == 4 &&
            !recovered.armed && !recovered.duration, "corruption and truncated final packet");
    for (size_t size = 0; size < sample.size(); size += 13) {
        const auto short_log = inspect(std::span(sample).first(size), true);
        if (short_log.recognized) require(short_log.path.empty(), "Explorer path allocation");
    }
    std::stop_source stop;
    stop.request_stop();
    Reader cancelled{sample};
    require(!flight::parse(Reader::next, &cancelled, stop.get_token()).recognized, "cancelled read");
}

void map_tests() {
    namespace maps = flight::maps;
    const maps::Projection projection({52, 179.9999});
    const double north = projection.north(50);
    require(north > 49.9 && north < 50.1, "local Mercator scale in metres");
    const auto tiles = maps::cover(projection, {-50, -50, 50, 50}, 18, 48);
    require(std::ranges::any_of(tiles, [](const auto& tile) { return tile.key.x == 0; }) &&
            std::ranges::any_of(tiles, [](const auto& tile) { return tile.key.x == (1 << 18) - 1; }),
            "tile addresses wrap across the antimeridian");
    require(std::ranges::all_of(tiles, [](const auto& tile) {
        return tile.bounds.east > tile.bounds.west && tile.bounds.north > tile.bounds.south;
    }), "tile extents in flight coordinates");
    require(maps::cover(projection, {-1e6, -1e6, 1e6, 1e6}, 19, 48).empty(), "bounded tile viewport");
    require(maps::url({22, 17, 35}) == L"https://mt1.google.com/vt/lyrs=y&x=17&y=35&z=22", "Google Hybrid tile address");
    require(maps::zoom_at(projection, 1e9) == maps::max_tile_zoom, "overzoom uses the highest available tile level");
}

void camera_tests() {
    constexpr auto quarter_turn = std::numbers::pi / 2;
    constexpr CameraPoint east{1, 0, 0};
    const auto close = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    TrajectoryCamera camera;
    camera.yaw(quarter_turn);
    require(close(camera.project(east).z, 1), "yaw turns the view horizontally");
    camera.reset(false);
    camera.pitch(quarter_turn);
    require(close(camera.project({0, 0, 1}).y, 1), "pitch turns the view vertically");
    require(!camera.ground_visible(), "edge-on ground has no tile footprint");
    camera.pitch(quarter_turn);
    require(camera.ground_visible(), "pitch continues through the horizon");
    camera.reset(false);
    camera.roll(quarter_turn);
    require(close(camera.project(east).y, 1), "roll rotates the screen around the view axis");

    camera.reset(true);
    camera.yaw(0.4);
    camera.pitch(0.3);
    camera.roll(0.8);
    const auto before = camera.project({120, -35, 28});
    camera.move(7, -3);
    const auto panned = camera.project({120, -35, 28});
    require(close(panned.x, before.x - 7) && close(panned.y, before.y + 3), "pan follows the rolled view");
    camera.center.z += 60;
    require(!close(camera.project({120, -35, 28}).y, panned.y), "camera elevation moves the view");
    for (const double pitch : {0.0, 0.9, 1.1}) {
        camera.pitch(pitch);
        require(camera.ground_visible(), "ground visible from both sides of the horizon");
        const auto projected = camera.project({120, -35, 0});
        const auto [e, n] = camera.ground(projected.x, projected.y);
        require(close(e, 120) && close(n, -35), "terrain and trajectory use inverse coordinates after rotation and movement");
    }
}

void handler_tests(const wchar_t* path, const Bytes& sample) {
    const auto dll = LoadLibraryW(path);
    require(dll != nullptr, "load Property Handler DLL");
    using ClassObject = HRESULT (WINAPI*)(REFCLSID, REFIID, void**);
    using CanUnload = HRESULT (WINAPI*)();
    const auto factory_fn = reinterpret_cast<ClassObject>(GetProcAddress(dll, "DllGetClassObject"));
    const auto can_unload = reinterpret_cast<CanUnload>(GetProcAddress(dll, "DllCanUnloadNow"));
    require(factory_fn && can_unload && can_unload() == S_OK, "handler COM exports");
    ComPtr<IClassFactory> factory;
    require(factory_fn(handler_clsid, IID_PPV_ARGS(&factory)) == S_OK, "class factory");
    const auto check = [&](const Bytes& bytes, bool recognized, bool whole) {
        ComPtr<IInitializeWithStream> handler;
        require(factory->CreateInstance(nullptr, IID_PPV_ARGS(&handler)) == S_OK, "IInitializeWithStream");
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
        require(stream && handler->Initialize(stream.Get(), STGM_READWRITE) == STG_E_ACCESSDENIED, "read-only init");
        require(handler->Initialize(stream.Get(), STGM_READ) == S_OK, "bounded initialization");
        ULARGE_INTEGER offset{};
        stream->Seek({}, STREAM_SEEK_CUR, &offset);
        require(offset.QuadPart == std::min(bytes.size(), probe_bytes), "actual IStream byte count");
        ComPtr<IPropertyStore> store;
        require(handler.As(&store) == S_OK, "IPropertyStore");
        DWORD count = 0;
        require(store->GetCount(&count) == S_OK && (recognized ? count >= 3 : count == 0), "available property enumeration");
        ComPtr<IPropertyStoreCapabilities> caps;
        require(handler.As(&caps) == S_OK && caps->IsPropertyWritable(key(Property::vehicle)) == S_FALSE, "read-only capability");
        PROPVARIANT value{};
        require(store->GetValue(key(Property::vehicle), &value) == S_OK &&
                (recognized ? value.vt == VT_LPWSTR && std::wstring_view(value.pwszVal) == L"Copter"
                            : value.vt == VT_EMPTY), "vehicle property");
        require(store->SetValue(key(Property::vehicle), value) == STG_E_ACCESSDENIED &&
                store->Commit() == STG_E_ACCESSDENIED, "no write methods");
        PropVariantClear(&value);
        require(store->GetValue(key(Property::board_serial), &value) == S_OK &&
                (recognized ? value.vt == VT_I4 && value.lVal == -123456 : value.vt == VT_EMPTY),
                "typed board serial property");
        PropVariantClear(&value);
        require(store->GetValue(key(Property::duration), &value) == S_OK &&
                (whole && recognized ? value.vt == VT_UI8 && value.uhVal.QuadPart == 70000000 : value.vt == VT_EMPTY),
                "typed duration property");
        PropVariantClear(&value);
    };
    check(sample, true, true);
    check(Bytes(probe_bytes * 2, 0x52), false, false);
    auto large = sample;
    large.resize(probe_bytes + 1);
    check(large, true, false);
    factory.Reset();
    require(factory_fn(thumbnail_clsid, IID_PPV_ARGS(&factory)) == S_OK, "thumbnail class factory");
    const auto thumbnail = [&](const Bytes& bytes, bool supported, size_t expected_read) {
        ComPtr<IInitializeWithStream> init;
        require(factory->CreateInstance(nullptr, IID_PPV_ARGS(&init)) == S_OK, "thumbnail stream initializer");
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
        require(stream && init->Initialize(stream.Get(), STGM_READ) == S_OK, "thumbnail stream initialization");
        ComPtr<IThumbnailProvider> provider;
        require(init.As(&provider) == S_OK, "IThumbnailProvider");
        HBITMAP image = nullptr;
        WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
        const auto result = provider->GetThumbnail(1024, &image, &alpha);
        DIBSECTION description{};
        const bool valid = image && GetObjectW(image, sizeof(description), &description) != 0;
        if (valid) {
            auto bits = static_cast<const uint32_t*>(description.dsBm.bmBits);
            const auto pixels = std::span(bits, 256u * 256);
            require(bits && std::ranges::all_of(pixels, [](auto p) { return p >> 24 == 255; }) &&
                std::ranges::any_of(pixels, [&](auto p) { return p != pixels.front(); }), "visible thumbnail pixels");
        }
        if (image) DeleteObject(image);
        require(supported ? result == S_OK && alpha == WTSAT_ARGB && valid &&
            description.dsBm.bmHeight == 256 && description.dsBm.bmWidth == 256 && description.dsBm.bmBitsPixel == 32
            : FAILED(result) && !valid, "bounded bitmap or no thumbnail");
        ULARGE_INTEGER offset{};
        stream->Seek({}, STREAM_SEEK_CUR, &offset);
        require(offset.QuadPart == expected_read, "thumbnail input byte limit");
    };
    thumbnail(sample, true, sample.size());
    thumbnail(Bytes(probe_bytes * 2, 0x52), false, probe_bytes);
    constexpr size_t thumbnail_cap = 8 * 1024 * 1024;
    large.resize(thumbnail_cap + 512);
    thumbnail(large, true, thumbnail_cap);
    factory.Reset();
    require(can_unload() == S_OK, "handler references released");
    FreeLibrary(dll);
}

void shell_check(const wchar_t* path, bool flight_log) {
    PROPERTYKEY named{};
    require(PSGetPropertyKeyFromName(L"FlightViewer.Vehicle", &named) == S_OK && named == key(Property::vehicle),
            "Windows registered the schema and mapped the canonical property name");
    ComPtr<IShellItem2> item;
    require(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item)) == S_OK, "Shell file item");
    ComPtr<IPropertyStore> store;
    require(item->GetPropertyStore(GPS_HANDLERPROPERTIESONLY, IID_PPV_ARGS(&store)) == S_OK, "registered Shell handler");
    PROPVARIANT value{};
    const auto result = store->GetValue(named, &value);
    const bool correct = SUCCEEDED(result) && (flight_log ? value.vt == VT_LPWSTR &&
        std::wstring_view(value.pwszVal) == L"Copter" : value.vt == VT_EMPTY);
    PropVariantClear(&value);
    require(correct, "Shell queried the correct flight property");
    ComPtr<IShellItemImageFactory> images;
    require(item.As(&images) == S_OK, "Shell thumbnail factory");
    HBITMAP bitmap{};
    const auto thumbnail_status = images->GetImage({128, 128}, SIIGBF_THUMBNAILONLY, &bitmap);
    const bool has_thumbnail = bitmap != nullptr && SUCCEEDED(thumbnail_status);
    if (bitmap) DeleteObject(bitmap);
    require(has_thumbnail == flight_log, "Windows thumbnail lookup for flight and generic BINs");
    if (flight_log) {
        ComPtr<IPropertyDescriptionList> list;
        require(item->GetPropertyDescriptionList(PKEY_PropList_PreviewDetails, IID_PPV_ARGS(&list)) == S_OK,
                "Shell resolved the PreviewDetails property list");
        UINT count = 0;
        list->GetCount(&count);
        bool found = false;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IPropertyDescription> property;
            PROPERTYKEY id{};
            if (SUCCEEDED(list->GetAt(i, IID_PPV_ARGS(&property))) && SUCCEEDED(property->GetPropertyKey(&id))) {
                found = found || IsEqualPropertyKey(id, named);
            }
        }
        require(found, "Shell property list includes FlightViewer.Vehicle");
    }
    std::cout << "Registered Windows Shell property lookup passed\n";
}

void save(const std::filesystem::path& path, const Bytes& bytes, unsigned mib) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (mib) {
        Bytes packet;
        record(packet, 82, 8, std::array<uint8_t, 64>{});
        Bytes block;
        while (block.size() < 1024 * 1024) block.insert(block.end(), packet.begin(), packet.end());
        uint64_t written = bytes.size();
        const uint64_t length = static_cast<uint64_t>(mib) << 20;
        while (written + packet.size() <= length) {
            const auto count = std::min<uint64_t>(block.size(), (length - written) / packet.size() * packet.size());
            stream.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(count));
            written += count;
        }
    }
    require(stream.good(), "write synthetic fixture");
}

double peak_mib() {
    PROCESS_MEMORY_COUNTERS memory{sizeof(memory)};
    return GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)) ?
        static_cast<double>(memory.PeakWorkingSetSize) / 1048576 : 0;
}

void probe_benchmark() {
    const auto sample = fixture();
    Bytes ordinary(probe_bytes, 0x53);
    const auto measure = [](const Bytes& bytes, bool recognized) {
        constexpr unsigned runs = 500;
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < runs; ++i) {
            require(inspect(bytes, recognized).recognized == recognized, "prefix benchmark result");
        }
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / runs;
    };
    std::cout << "unrelated_256_KiB_probe_ms=" << measure(ordinary, false)
              << " small_log_properties_ms=" << measure(sample, true) << '\n';
}
}

int wmain(int argc, wchar_t** argv) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        if (argc == 2 && std::wstring_view(argv[1]) == L"--schema-absent") {
            PROPERTYKEY property{};
            require(FAILED(PSGetPropertyKeyFromName(L"FlightViewer.Vehicle", &property)), "schema survived uninstall");
        } else if (argc == 2 && std::wstring_view(argv[1]) == L"--probe-benchmark") {
            probe_benchmark();
        } else if (argc >= 3 && std::wstring_view(argv[1]) == L"--generate") {
            const unsigned mib = argc >= 4 ? static_cast<unsigned>(std::stoul(argv[3])) : 0;
            save(argv[2], fixture(), mib);
        } else if (argc == 4 && std::wstring_view(argv[1]) == L"--shell-check") {
            shell_check(argv[2], std::wstring_view(argv[3]) == L"flight");
        } else if (argc == 3 && std::wstring_view(argv[1]) == L"--benchmark") {
            const auto size = std::filesystem::file_size(argv[2]);
            const auto begin = std::chrono::steady_clock::now();
            const auto log = from_file(argv[2]);
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            require(log.recognized, "benchmark log recognized");
            std::cout << "MiB=" << static_cast<double>(size) / 1048576 << " seconds=" << seconds
                      << " MiB/s=" << static_cast<double>(size) / 1048576 / seconds
                      << " peak_working_set_MiB=" << peak_mib() << " path_points=" << log.path.size() << '\n';
        } else {
            require(argc == 2, "specify the Property Handler DLL");
            const auto sample = fixture();
            parser_tests(sample);
            map_tests();
            camera_tests();
            handler_tests(argv[1], sample);
            std::cout << "DataFlash, camera and native Property Handler checks passed\n";
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        if (SUCCEEDED(com)) CoUninitialize();
        return 1;
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}
