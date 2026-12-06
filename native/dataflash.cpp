#include "dataflash.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <string_view>
#include <utility>

namespace flight {
namespace {
using Bytes = std::span<const uint8_t>;
using namespace std::literals;

constexpr uint8_t sync1 = 0xa3, sync2 = 0x95, fmt_id = 0x80;
constexpr size_t fmt_length = 89;
constexpr double radians = radians_per_degree;
constexpr double max_boot_seconds = 90 * 86400;

enum class Kind { skip, message, version, gps, gps2, position, ahrs, origin, arm, event, mode, battery, parm, format_units, attitude };
constexpr std::array names{"", "MSG", "VER", "GPS", "GPS2", "POS", "AHR2", "ORGN", "ARM", "EV", "MODE", "BAT", "PARM", "FMTU", "ATT"};

enum Field { time_us, time_ms, message, version, build, latitude, longitude, alt, home_alt, origin_type,
    instance, fix, week, week_ms, speed, used, arm_state, event_id, mode_number, mode, capacity,
    parameter, parameter_value, format_type, roll, field_count };
constexpr std::array labels{"TimeUS", "TimeMS", "Message", "FWS", "BU", "Lat", "Lng", "Alt", "RelHomeAlt", "Type",
    "I", "Status", "GWk", "GMS", "Spd", "U", "ArmState", "Id", "ModeNum", "Mode", "CurrTot",
    "Name", "Value", "FmtType", "Roll"};

struct Column { uint8_t offset = 0; char code = 0; };
struct Layout {
    uint8_t length = 0;
    Kind kind = Kind::skip;
    std::array<Column, field_count> column{};
};

constexpr unsigned width(char code) {
    switch (code) {
    case 'b': case 'B': case 'M': return 1;
    case 'h': case 'H': case 'c': case 'C': return 2;
    case 'i': case 'I': case 'f': case 'e': case 'E': case 'L': case 'n': return 4;
    case 'q': case 'Q': case 'd': return 8;
    case 'N': return 16;
    case 'a': case 'Z': return 64;
    default: return 0;
    }
}

std::string_view fixed_string(Bytes bytes, size_t offset, size_t length) {
    auto view = std::string_view(reinterpret_cast<const char*>(bytes.data() + offset), length);
    return view.substr(0, view.find('\0'));
}

bool definition(Bytes bytes, Layout& layout, bool& self) {
    const auto name = fixed_string(bytes, 5, 4);
    const auto format = fixed_string(bytes, 9, 16);
    auto columns = fixed_string(bytes, 25, 64);
    if (name.empty() || format.empty() || !std::ranges::all_of(name, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    })) return false;

    self = bytes[3] == fmt_id;
    if (self && (name != "FMT" || format != "BBnNZ" || columns != "Type,Length,Name,Format,Columns")) return false;
    const auto known = std::ranges::find(names, name);
    if (known != names.end()) layout.kind = static_cast<Kind>(known - names.begin());
    unsigned offset = 3;
    for (char code : format) {
        const auto length = width(code);
        if (!length || offset + length > bytes[4] || columns.empty()) return false;
        const auto separator = columns.find(',');
        auto label = columns.substr(0, separator);
        if (label == "Inst" || label == "Instance") label = "I";
        if (label == "Lon") label = "Lng";
        const auto found = std::ranges::find(labels, label);
        const auto field = found - labels.begin();
        if (found != labels.end() && !layout.column[field].offset) {
            layout.column[field] = {static_cast<uint8_t>(offset), code};
        }
        offset += length;
        columns = separator == std::string_view::npos ? ""sv : columns.substr(separator + 1);
    }
    if (offset != bytes[4] || !columns.empty()) return false;
    layout.length = bytes[4];
    return true;
}

template<class T> T load(const uint8_t* data) {
    T value;
    std::memcpy(&value, data, sizeof value);
    return value;
}

struct Record {
    const uint8_t* data;
    const Layout& layout;
    double number(Field field) const {
        const auto [offset, code] = layout.column[field];
        const auto* p = data + offset;
        switch (code) {
        case 'B': case 'M': return *p;
        case 'b': return load<int8_t>(p);
        case 'H': return load<uint16_t>(p);
        case 'h': return load<int16_t>(p);
        case 'I': return load<uint32_t>(p);
        case 'i': return load<int32_t>(p);
        case 'Q': return static_cast<double>(load<uint64_t>(p));
        case 'q': return static_cast<double>(load<int64_t>(p));
        case 'f': return load<float>(p);
        case 'd': return load<double>(p);
        case 'c': return load<int16_t>(p) * 0.01;
        case 'C': return load<uint16_t>(p) * 0.01;
        case 'e': return load<int32_t>(p) * 0.01;
        case 'E': return load<uint32_t>(p) * 0.01;
        case 'L': return load<int32_t>(p) * 1e-7;
        default: return std::numeric_limits<double>::quiet_NaN();
        }
    }
    double seconds() const {
        const auto us = layout.column[time_us];
        if (us.code == 'Q') return static_cast<double>(load<uint64_t>(data + us.offset)) * 1e-6;
        return number(time_ms) * 0.001;
    }
    std::string_view string(Field field) const {
        const auto [offset, code] = layout.column[field];
        if (code != 'n' && code != 'N' && code != 'Z') return {};
        return fixed_string({data, layout.length}, offset, width(code));
    }
};

bool signature(const Layout& layout) {
    const auto has = [&](Field field) { return layout.column[field].offset != 0; };
    if (!has(time_us) && !has(time_ms)) return false;
    switch (layout.kind) {
    case Kind::message: return has(message);
    case Kind::version: return has(version);
    case Kind::gps: case Kind::gps2: return has(latitude) && has(longitude) && has(week) && has(fix);
    case Kind::position: return has(latitude) && has(longitude) && has(home_alt);
    case Kind::ahrs: return has(latitude) && has(longitude) && has(roll);
    case Kind::origin: return has(latitude) && has(longitude) && has(origin_type);
    case Kind::arm: return has(arm_state);
    case Kind::event: return has(event_id);
    case Kind::mode: return has(mode_number) || has(mode);
    case Kind::battery: return has(capacity);
    case Kind::parm: return has(parameter) && has(parameter_value);
    case Kind::format_units: return has(format_type);
    case Kind::attitude: return has(roll);
    default: return false;
    }
}

bool recognize(Bytes bytes) {
    std::array<uint8_t, 256> lengths{};
    unsigned evidence = 0, consecutive = 0;
    bool have_self = false;
    for (size_t p = 0; p + 3 <= bytes.size();) {
        if (bytes[p] == sync1 && bytes[p + 1] == sync2) {
            const auto id = bytes[p + 2];
            if (id == fmt_id && bytes.size() - p >= fmt_length) {
                Layout layout;
                bool self;
                if (definition(bytes.subspan(p, fmt_length), layout, self)) {
                    have_self |= self;
                    if (signature(layout)) evidence |= 1u << static_cast<unsigned>(layout.kind);
                    lengths[bytes[p + 3]] = layout.length;
                    p += fmt_length;
                    ++consecutive;
                    if (consecutive >= 4 && std::popcount(evidence) >= (have_self ? 2 : 4)) return true;
                    continue;
                }
            } else if (id != fmt_id && lengths[id] && bytes.size() - p >= lengths[id]) {
                p += lengths[id];
                ++consecutive;
                if (consecutive >= 4 && std::popcount(evidence) >= (have_self ? 2 : 4)) return true;
                continue;
            }
        }
        consecutive = 0;
        ++p;
    }
    return false;
}

void maximum(std::optional<double>& current, double value) {
    if (std::isfinite(value) && (!current || value > *current)) current = value;
}

struct Position { double lat, lon, height; };
std::optional<Position> position(const Record& record) {
    const double lat = record.number(latitude), lon = record.number(longitude), h = record.number(alt);
    if (!(std::abs(lat) <= 90 && std::abs(lon) <= 180) || (lat == 0 && lon == 0)) return {};
    return Position{lat, lon, std::abs(h) <= 30000 ? h : unknown_height};
}

double distance(Position a, Position b) {
    const double y = b.lat - a.lat;
    const double x = std::remainder(b.lon - a.lon, 360.0) * std::cos((a.lat + b.lat) * 0.5 * radians);
    if (std::abs(x) < 0.05 && std::abs(y) < 0.05) return std::hypot(x, y) * metres_per_degree;
    const double lat = std::sin(y * radians * 0.5);
    const double lon = std::sin(std::remainder(b.lon - a.lon, 360.0) * radians * 0.5);
    const double haversine = lat * lat + lon * lon * std::cos(a.lat * radians) * std::cos(b.lat * radians);
    return 12742017.6 * std::asin(std::sqrt(std::clamp(haversine, 0.0, 1.0)));
}

struct Track {
    std::optional<Position> anchor, previous;
    std::optional<double> travelled, from_home, highest;
    double last = 0, longitude_scale = 0;
    std::vector<Point> points;
    Point tail{};
    size_t valid = 0;
    double interval = 0.1;
    bool pending_gap = false, pending_display_gap = false;

    void add(double t, const std::optional<Position>& fix_position, double h,
             const std::optional<Position>& home, bool keep_points) {
        if (!fix_position) {
            pending_gap = true;
            return;
        }
        const Position p = *fix_position;
        if (valid && t <= last) return;
        bool gap = !previous || pending_gap || t - last > 10;
        pending_gap = false;
        if (!gap) {
            const double step = distance(*previous, p);
            if (step <= 10 + 400 * (t - last)) travelled = travelled.value_or(0) + step;
            else gap = true;
        }
        if (!anchor) {
            anchor = p;
            longitude_scale = metres_per_degree * std::cos(p.lat * radians);
        }
        if (home) maximum(from_home, distance(*home, p));
        if (std::abs(h) <= 30000) maximum(highest, h);
        else h = unknown_height;
        ++valid;
        if (keep_points) {
            pending_display_gap |= gap;
            tail = {t, static_cast<float>(std::remainder(p.lon - anchor->lon, 360.0) * longitude_scale),
                static_cast<float>((p.lat - anchor->lat) * metres_per_degree), static_cast<float>(h), pending_display_gap};
            if (points.empty() || t - points.back().time >= interval) {
                if (points.size() == 24000) {
                    for (size_t i = 1; i < points.size(); ++i) {
                        if (i % 2 == 0) points[i / 2] = points[i];
                        else if (points[i].starts_segment && i + 1 < points.size()) points[i + 1].starts_segment = true;
                    }
                    points.resize(points.size() / 2);
                    interval *= 2;
                    tail.starts_segment |= points.back().time + 10 < t;
                }
                points.push_back(tail);
                pending_display_gap = false;
            }
        }
        previous = p;
        last = t;
    }

    std::vector<Point> finish() {
        if (!points.empty() && points.back().time != tail.time) points.push_back(tail);
        return std::move(points);
    }
};

constexpr auto gps_epoch = std::chrono::sys_days(std::chrono::year{1980}/1/6);
constexpr std::array leap_dates{19810701, 19820701, 19830701, 19850701, 19880101, 19900101,
    19910101, 19920701, 19930701, 19940701, 19960101, 19970701, 19990101, 20060101, 20090101,
    20120701, 20150701, 20170101};

std::optional<double> gps_offset(double w, double ms, double boot) {
    if (!(w >= 1024 && w < 8192 && std::floor(w) == w && ms >= 0 && ms < 604800000)) return {};
    const double gps = w * 604800 + ms * 0.001;
    int leaps = 0;
    for (const auto date : leap_dates) {
        using namespace std::chrono;
        const auto midnight = sys_days(year{date / 10000}/(date / 100 % 100)/(date % 100));
        const double leap = static_cast<double>(duration_cast<seconds>(midnight - gps_epoch).count()) + leaps + 1;
        if (gps < leap - 1) break;
        if (gps < leap) return {};
        ++leaps;
    }
    return gps - leaps - boot;
}

struct Receiver {
    Track track;
    std::optional<double> clock, max_speed;
    double previous_speed = 0, last_speed = -1, speed_integral = 0, speed_time = 0;
    bool bad_clock = false, selected = false;
};

struct Transition {
    std::optional<double> start;
    double sum = 0;
    unsigned count = 0;
    bool unclear = false;

    std::optional<Interval> change(double t, bool active) {
        if (active) {
            if (!start) start = t;
        } else if (start) {
            if (t < *start) return {};
            const Interval result{*start, t};
            start.reset();
            if (result.end > result.start) {
                sum += result.end - result.start;
                ++count;
                return result;
            }
        } else if (!count) unclear = true;
        return {};
    }
};

struct Battery {
    std::optional<double> first;
    double last = 0;
    unsigned samples = 0;
    bool reset = false;
    void add(double value) {
        if (!(value >= 0 && value < 1e9)) return;
        if (!first) first = value;
        else if (value + 0.01 < last) reset = true;
        last = value;
        ++samples;
    }
};

std::string printable(std::string_view value) {
    if (std::ranges::any_of(value, [](unsigned char c) { return c < 32 || c > 126; })) return {};
    return std::string(value);
}

std::string identify(std::string_view name, double type) {
    constexpr std::array vehicles{
        std::pair{"ArduCopter"sv, "Copter"sv}, std::pair{"ArduPlane"sv, "Plane"sv}, std::pair{"ArduRover"sv, "Rover"sv},
        std::pair{"APM:Rover"sv, "Rover"sv}, std::pair{"Rover"sv, "Rover"sv}, std::pair{"ArduSub"sv, "Sub"sv},
        std::pair{"ArduHeli"sv, "Helicopter"sv}, std::pair{"AntennaTracker"sv, "Antenna tracker"sv},
        std::pair{"ArduBlimp"sv, "Blimp"sv}, std::pair{"Blimp"sv, "Blimp"sv}};
    for (auto [prefix, vehicle] : vehicles) {
        if (name.starts_with(prefix) && (name.size() == prefix.size() || name[prefix.size()] == ' ')) return std::string(vehicle);
    }
    if (type == 1) return "Rover";
    if (type == 2) return "Plane";
    if (type == 3) return "Copter";
    if (type == 4) return "Antenna tracker";
    if (type == 7) return "Sub";
    if (type == 9) return "Blimp";
    return {};
}

class Scan {
    std::array<Layout, 256> layouts{};
    std::array<Receiver, instance_count> receivers{};
    std::array<Battery, instance_count> batteries{};
    std::optional<Position> home;
    Track estimator, secondary;
    Transition armed, events_armed, airborne;
    double first = max_boot_seconds, last = 0;
    bool have_modern_system_id = false;
    bool have_arm = false, broken = false, recovering = false;
    const bool detailed;
    Log result;

    void identity(const Record& r, bool structured) {
        const auto text = r.string(structured ? version : message);
        const auto vehicle = identify(text, structured ? r.number(build) : unknown_height);
        if (!vehicle.empty()) {
            result.vehicle = vehicle;
            if (structured || result.firmware.empty()) result.firmware = printable(text);
        }
        if (structured && !text.empty()) result.firmware = printable(text);

        // Startup MSG can contain a board name alone (SITL), or a board name followed by its CPU ID.
        if (structured || text.empty() || result.firmware.empty() || !result.hardware.empty()) return;
        if (text == "SITL") result.hardware = "SITL";
        const auto space = text.find(' ');
        if (space == std::string_view::npos || !space || space > 35 || text.size() - space != 27) return;
        const auto serial = text.substr(space + 1);
        for (size_t j = 0; j < serial.size(); ++j) {
            const char c = serial[j];
            if (j == 8 || j == 17) {
                if (c != ' ') return;
            } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return;
        }
        result.hardware = printable(text.substr(0, space));
    }

    void gps(const Record& r, double t) {
        double index = r.number(instance);
        if (!r.layout.column[instance].offset) index = r.layout.kind == Kind::gps2 ? 1 : 0;
        if (!(index >= 0 && index < instance_count && std::floor(index) == index)) return;
        auto& receiver = receivers[static_cast<size_t>(index)];
        const double status = r.number(fix);
        if (status >= 0 && status <= 8 && std::floor(status) == status) {
            const auto type = static_cast<unsigned>(status);
            if (!result.fix || type > *result.fix) result.fix = type;
        }
        const bool usable = status >= 3 && status <= 8;
        if (usable) {
            if (auto clock = gps_offset(r.number(week), r.number(week_ms), t)) {
                if (!receiver.clock) receiver.clock = *clock;
                else if (std::abs(*clock - *receiver.clock) > 2) receiver.bad_clock = true;
            }
            if (r.number(used) == 1) receiver.selected = true;
        }
        auto p = usable ? position(r) : std::nullopt;
        const double height = p && home ? p->height - home->height : unknown_height;
        receiver.track.add(t, p, height, home, detailed);
        const double velocity = r.number(speed);
        if (usable && velocity >= 0 && velocity <= 400 && t > receiver.last_speed) {
            maximum(receiver.max_speed, velocity);
            const double dt = t - receiver.last_speed;
            if (receiver.last_speed >= 0 && dt <= 10) {
                receiver.speed_integral += (velocity + receiver.previous_speed) * dt * 0.5;
                receiver.speed_time += dt;
            }
            receiver.previous_speed = velocity;
            receiver.last_speed = t;
        } else if (!usable) receiver.last_speed = -1;
    }

    void record(const Record& r) {
        const double t = r.seconds();
        if (!(t >= 0 && t < max_boot_seconds)) return;
        first = std::min(first, t);
        last = std::max(last, t);
        switch (r.layout.kind) {
        case Kind::message: identity(r, false); break;
        case Kind::version: identity(r, true); break;
        case Kind::gps: case Kind::gps2: gps(r, t); break;
        case Kind::position: {
            auto p = position(r);
            auto h = r.number(home_alt);
            if (!std::isfinite(h) && p && home) h = p->height - home->height;
            estimator.add(t, p, h, home, detailed);
            break;
        }
        case Kind::ahrs: {
            auto p = position(r);
            secondary.add(t, p, p && home ? p->height - home->height : unknown_height, home, detailed);
            break;
        }
        case Kind::origin:
            if (r.number(origin_type) == 1) home = position(r);
            break;
        case Kind::arm: {
            const auto state = r.number(arm_state);
            if (state == 0 || state == 1) {
                have_arm = true;
                armed.change(t, state == 1);
            }
            break;
        }
        case Kind::event: {
            const auto id = r.number(event_id);
            if (id == 10 || id == 11) events_armed.change(t, id == 10);
            if (id == 18 || id == 28) {
                if (auto interval = airborne.change(t, id == 28); interval && result.flights.size() < 512) {
                    result.flights.push_back(*interval);
                }
            }
            break;
        }
        case Kind::mode: {
            const auto number = r.layout.column[mode_number].offset ? r.number(mode_number) : r.number(mode);
            if (number >= 0 && number < 256 && std::floor(number) == number) result.modes.set(static_cast<size_t>(number));
            break;
        }
        case Kind::battery: {
            const double index = r.layout.column[instance].offset ? r.number(instance) : 0;
            if (index >= 0 && index < instance_count && std::floor(index) == index) {
                batteries[static_cast<size_t>(index)].add(r.number(capacity));
            }
            break;
        }
        case Kind::parm: {
            const auto name = r.string(parameter);
            const auto value = r.number(parameter_value);
            if ((name == "MAV_SYSID" || name == "SYSID_THISMAV") && value >= 1 && value <= 255 &&
                std::floor(value) == value && (!result.system_id || (name == "MAV_SYSID" && !have_modern_system_id))) {
                result.system_id = static_cast<unsigned>(value);
                have_modern_system_id = name == "MAV_SYSID";
            }
            if (name == "BRD_SERIAL_NUM" && !result.board_serial && value >= -8388608 && value <= 8388607 &&
                std::floor(value) == value) result.board_serial = static_cast<int32_t>(value);
            break;
        }
        default: break;
        }
    }

public:
    explicit Scan(bool keep_path) : detailed(keep_path) {}

    size_t consume(Bytes data, bool last_block) {
        size_t at = 0;
        while (data.size() - at >= 3) {
            if (data[at] == sync1 && data[at + 1] == sync2) {
                const auto id = data[at + 2];
                const unsigned length = id == fmt_id ? fmt_length : layouts[id].length;
                if (length > data.size() - at) {
                    if (!last_block) break;
                } else if (id == fmt_id) {
                    Layout layout;
                    bool self;
                    if (definition(data.subspan(at, length), layout, self)) {
                        layouts[data[at + 3]] = layout;
                        at += length;
                        recovering = false;
                        continue;
                    }
                } else if (length) {
                    const auto& layout = layouts[id];
                    record({data.data() + at, layout});
                    at += length;
                    recovering = false;
                    continue;
                }
            }
            if (!recovering) {
                estimator.pending_gap = secondary.pending_gap = true;
                for (auto& r : receivers) r.track.pending_gap = true;
            }
            broken = recovering = true;
            ++at;
        }
        if (last_block && at != data.size()) broken = true;
        return at;
    }

    Log finish(bool complete) {
        result.recognized = true;
        result.damaged = broken && complete;
        const Receiver* primary = &receivers.front();
        for (const auto& receiver : receivers) {
            if ((!primary->track.valid && receiver.track.valid) ||
                (!primary->selected && receiver.selected && receiver.track.valid)) primary = &receiver;
        }

        auto clock = primary->clock;
        if (primary->bad_clock) clock.reset();
        for (const auto& receiver : receivers) {
            if (!receiver.clock || receiver.bad_clock) continue;
            if (!clock) {
                if (!primary->bad_clock) clock = receiver.clock;
            } else if (std::abs(*clock - *receiver.clock) > 2) {
                clock.reset();
                break;
            }
        }
        if (clock && first <= last) {
            result.start_utc = gps_epoch + std::chrono::seconds(static_cast<int64_t>(std::llround(first + *clock)));
        }
        if (!complete) return std::move(result);

        if (last > first && !broken) result.duration = last - first;
        const auto& arm = have_arm ? armed : events_armed;
        if (arm.count && !arm.start && !arm.unclear && !broken) result.armed = arm.sum;
        if ((result.vehicle == "Copter" || result.vehicle == "Helicopter" || result.vehicle == "Plane") &&
            airborne.count && !airborne.start && !broken) {
            result.airborne = airborne.sum;
            result.flight_count = airborne.count;
        }
        auto& gnss = receivers[static_cast<size_t>(primary - receivers.data())];
        auto& track = estimator.valid >= 2 ? estimator : gnss.track.valid >= 2 ? gnss.track :
                      secondary.valid >= 2 ? secondary : estimator.valid ? estimator :
                      gnss.track.valid ? gnss.track : secondary;
        result.distance = track.travelled;
        result.from_home = track.from_home;
        result.altitude = track.highest;
        result.path = track.finish();
        if (!result.path.empty()) result.path_origin = Coordinates{track.anchor->lat, track.anchor->lon};
        result.max_speed = primary->max_speed;
        if (primary->speed_time > 0) result.average_speed = primary->speed_integral / primary->speed_time;
        for (size_t i = 0; i < batteries.size(); ++i) {
            const auto& battery = batteries[i];
            if (!battery.reset && battery.samples >= 2) result.battery[i] = std::max(0.0, battery.last - *battery.first);
        }
        return std::move(result);
    }
};
}

Log inspect(Bytes prefix, bool whole_file) {
    if (!recognize(prefix.first(std::min(prefix.size(), probe_bytes)))) return {};
    Scan scan(false);
    scan.consume(prefix, whole_file);
    return scan.finish(whole_file);
}

Log parse(Read read, void* source, std::stop_token stop) {
    std::vector<uint8_t> buffer(1024 * 1024);
    size_t length = read(source, {buffer.data(), probe_bytes});
    if (stop.stop_requested() || !recognize({buffer.data(), length})) return {};
    Scan scan(true);
    bool eof = length < probe_bytes;
    while (!stop.stop_requested()) {
        const auto consumed = scan.consume({buffer.data(), length}, eof);
        if (eof) return scan.finish(true);
        const auto remaining = length - consumed;
        if (remaining) std::memmove(buffer.data(), buffer.data() + consumed, remaining);
        const auto count = read(source, std::span(buffer).subspan(remaining));
        length = remaining + count;
        eof = length < buffer.size();
    }
    return {};
}

std::wstring mode_name(std::string_view vehicle, unsigned mode) {
    static constexpr std::array copter{L"Stabilize", L"Acro", L"Alt Hold", L"Auto", L"Guided", L"Loiter",
        L"RTL", L"Circle", L"", L"Land", L"", L"Drift", L"", L"Sport", L"Flip", L"AutoTune",
        L"PosHold", L"Brake", L"Throw", L"Avoid ADS-B", L"Guided No GPS", L"Smart RTL", L"FlowHold",
        L"Follow", L"ZigZag", L"System ID", L"Autorotate", L"Auto RTL"};
    static constexpr std::array plane{L"Manual", L"Circle", L"Stabilize", L"Training", L"Acro",
        L"Fly By Wire A", L"Fly By Wire B", L"Cruise", L"AutoTune", L"", L"Auto", L"RTL", L"Loiter",
        L"Takeoff", L"Avoid ADS-B", L"Guided", L"Initialising", L"QStabilize", L"QHover", L"QLoiter", L"QLand",
        L"QRTL", L"QAutoTune", L"QAcro", L"Thermal", L"Loiter Alt QLand", L"AutoLand"};
    static constexpr std::array rover{L"Manual", L"Acro", L"", L"Steering", L"Hold", L"Loiter", L"Follow",
        L"Simple", L"Dock", L"Circle", L"Auto", L"RTL", L"Smart RTL", L"", L"", L"Guided", L"Initialising"};
    std::span<const wchar_t* const> modes;
    if (vehicle == "Copter" || vehicle == "Helicopter") modes = copter;
    else if (vehicle == "Plane") modes = plane;
    else if (vehicle == "Rover") modes = rover;
    if (mode < modes.size() && *modes[mode]) return modes[mode];
    return L"Mode " + std::to_wstring(mode);
}
}
