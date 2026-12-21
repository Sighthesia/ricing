#pragma once
#include <gio/gio.h>
#include <glib.h>
#include <string>
#include <string_view>

// Pure sunrise/sunset timetable and light/dark resolution. Mirrors
// services/SolarCalc.js and services/ColorSchemeLogic.js so the standalone
// shell follows the same automatic-mode contract as Quick.
struct SolarTimes {
    int sunrise = 390, sunset = 1110;
    bool polarDay = false, polarNight = false;
};

bool validLatitude(std::string_view value);
bool validLongitude(std::string_view value);
bool parseLatitude(std::string_view value, double &out);
bool parseLongitude(std::string_view value, double &out);
SolarTimes calcSunTimes(int year, int month, int day, double latitude, double longitude, int tzOffsetMinutes);
SolarTimes solarTimesForDate(GDateTime *now, double latitude, double longitude);

struct BarSettings;
// Resolve the painted mode from colorScheme/colorSchemeAutoMode, the local
// clock and OS scheme. Location mode uses the solar timetable when the
// configured coordinates are valid; system mode falls back to the timetable
// when the desktop reports no preference.
bool effectiveLight(const BarSettings &settings, GDateTime *now, std::string_view systemScheme);

// Reads org.gnome.desktop.interface color-scheme (the preference
// apply_app_themes.py writes) for colorSchemeAutoMode=system. Empty means the
// desktop reports no preference, which falls back to the time timetable.
class SystemColorScheme {
  public:
    SystemColorScheme();
    ~SystemColorScheme();
    SystemColorScheme(const SystemColorScheme &) = delete;
    SystemColorScheme &operator=(const SystemColorScheme &) = delete;
    std::string mode() const;

  private:
    GSettings *settings_ = nullptr;
};
