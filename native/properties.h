#pragma once
#include <windows.h>
#include <propsys.h>
#include <propkeydef.h>

namespace flight {
inline constexpr GUID handler_clsid{0x73216855, 0x97fb, 0x49d2, {0xa6, 0xb6, 0xbe, 0x68, 0x32, 0x20, 0xbb, 0x27}};
inline constexpr GUID thumbnail_clsid{0x79ca5045, 0x897b, 0x4f0b, {0xaf, 0x9f, 0x83, 0x25, 0x96, 0xac, 0xab, 0x33}};
inline constexpr GUID property_set{0x0e088d68, 0x249d, 0x42c4, {0xa5, 0x96, 0xff, 0x32, 0x60, 0x5c, 0x0d, 0xa1}};
enum class Property : DWORD { date = 2, start, vehicle, firmware, hardware, duration, armed, airborne,
    flights, distance, altitude, speed, battery, system_id, board_serial };
constexpr PROPERTYKEY key(Property id) { return {property_set, static_cast<DWORD>(id)}; }
}
