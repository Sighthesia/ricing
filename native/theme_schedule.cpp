#include "theme_schedule.h"
#include "bar_state.h"
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace {
constexpr double kZenith = 90.833;
constexpr int kMinutesPerDay = 1440;

double deg2rad(double degrees) { return degrees * std::numbers::pi / 180.0; }
double rad2deg(double radians) { return radians * 180.0 / std::numbers::pi; }

bool parseNumber(std::string_view raw, double &out) {
    size_t begin = 0, end = raw.size();
    while (begin < end && g_ascii_isspace(raw[begin]))
        ++begin;
    while (end > begin && g_ascii_isspace(raw[end - 1]))
        --end;
    if (begin == end)
        return false;
    const std::string text(raw.substr(begin, end - begin));
    char *stop = nullptr;
    errno = 0;
    const double value = g_ascii_strtod(text.c_str(), &stop);
    if (!stop || stop == text.c_str() || *stop != '\0' || errno == ERANGE || !std::isfinite(value))
        return false;
    out = value;
    return true;
}

int clampMinute(int minutes) {
    minutes %= kMinutesPerDay;
    return minutes < 0 ? minutes + kMinutesPerDay : minutes;
}

int dayOfYear(int year, int month, int day) {
    static constexpr int before[] = {0, 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int days = before[month] + day;
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month > 2 && leap)
        ++days;
    return days;
}

double eventMinutes(int dayOfYear, double latitude, double longitude, int tzOffsetMinutes, bool sunrise) {
    const double lngHour = longitude / 15.0;
    const double t = dayOfYear + (sunrise ? (6.0 - lngHour) / 24.0 : (18.0 - lngHour) / 24.0);
    const double m = 0.9856 * t - 3.289;
    double l = m + 1.916 * std::sin(deg2rad(m)) + 0.020 * std::sin(deg2rad(2.0 * m)) + 282.634;
    l = std::fmod(l, 360.0);
    if (l < 0)
        l += 360.0;
    double ra = rad2deg(std::atan(0.91764 * std::tan(deg2rad(l))));
    ra = std::fmod(ra, 360.0);
    if (ra < 0)
        ra += 360.0;
    const double lQuadrant = std::floor(l / 90.0) * 90.0;
    const double raQuadrant = std::floor(ra / 90.0) * 90.0;
    ra = (ra + (lQuadrant - raQuadrant)) / 15.0;
    const double sinDec = 0.39782 * std::sin(deg2rad(l));
    const double cosDec = std::cos(std::asin(sinDec));
    const double cosH =
        (std::cos(deg2rad(kZenith)) - sinDec * std::sin(deg2rad(latitude))) /
        (cosDec * std::cos(deg2rad(latitude)));
    if (cosH > 1.0 || cosH < -1.0)
        return -1.0;
    double h = sunrise ? 360.0 - rad2deg(std::acos(cosH)) : rad2deg(std::acos(cosH));
    h /= 15.0;
    const double localTime = h + ra - 0.06571 * t - 6.622;
    double ut = localTime - lngHour;
    ut = std::fmod(ut, 24.0);
    if (ut < 0)
        ut += 24.0;
    double local = std::fmod(ut * 60.0 + tzOffsetMinutes, double(kMinutesPerDay));
    if (local < 0)
        local += kMinutesPerDay;
    return clampMinute(int(std::floor(local + 0.5)));
}
} // namespace

bool parseLatitude(std::string_view value, double &out) {
    double parsed = 0;
    if (!parseNumber(value, parsed) || parsed < -90.0 || parsed > 90.0)
        return false;
    out = parsed;
    return true;
}

bool parseLongitude(std::string_view value, double &out) {
    double parsed = 0;
    if (!parseNumber(value, parsed) || parsed < -180.0 || parsed > 180.0)
        return false;
    out = parsed;
    return true;
}

bool validLatitude(std::string_view value) {
    double ignored = 0;
    return parseLatitude(value, ignored);
}

bool validLongitude(std::string_view value) {
    double ignored = 0;
    return parseLongitude(value, ignored);
}

SolarTimes calcSunTimes(int year, int month, int day, double latitude, double longitude, int tzOffsetMinutes) {
    SolarTimes fallback;
    if (!std::isfinite(latitude) || !std::isfinite(longitude) || latitude < -90.0 || latitude > 90.0 ||
        longitude < -180.0 || longitude > 180.0 || month < 1 || month > 12 || day < 1 || day > 31)
        return fallback;
    const int n = dayOfYear(year, month, day);
    const int rise = int(eventMinutes(n, latitude, longitude, tzOffsetMinutes, true));
    const int set = int(eventMinutes(n, latitude, longitude, tzOffsetMinutes, false));
    if (rise < 0 || set < 0) {
        const double lngHour = longitude / 15.0;
        const double t = n + (12.0 - lngHour) / 24.0;
        const double m = 0.9856 * t - 3.289;
        const double l = m + 1.916 * std::sin(deg2rad(m)) + 0.020 * std::sin(deg2rad(2.0 * m)) + 282.634;
        const double sinDec = 0.39782 * std::sin(deg2rad(l));
        const double cosDec = std::cos(std::asin(sinDec));
        const double cosH =
            (std::cos(deg2rad(kZenith)) - sinDec * std::sin(deg2rad(latitude))) /
            (cosDec * std::cos(deg2rad(latitude)));
        if (cosH < -1.0)
            return {0, 1439, true, false};
        return {0, 0, false, true};
    }
    return {clampMinute(rise), clampMinute(set), false, false};
}

SolarTimes solarTimesForDate(GDateTime *now, double latitude, double longitude) {
    if (!now)
        return {};
    const int offsetMinutes = int(g_date_time_get_utc_offset(now) / (60LL * G_USEC_PER_SEC));
    return calcSunTimes(g_date_time_get_year(now), g_date_time_get_month(now), g_date_time_get_day_of_month(now),
                        latitude, longitude, offsetMinutes);
}

bool effectiveLight(const BarSettings &settings, GDateTime *now, std::string_view systemScheme) {
    if (!settings.automatic)
        return settings.light;
    const std::string &mode = settings.colorSchemeAutoMode;
    if (mode == "system") {
        if (systemScheme == "dark")
            return false;
        if (systemScheme == "light")
            return true;
    }
    int rise = settings.sunrise, set = settings.sunset;
    if (mode == "location" && now) {
        double latitude = 0, longitude = 0;
        if (parseLatitude(settings.autoLatitude, latitude) && parseLongitude(settings.autoLongitude, longitude)) {
            const auto solar = solarTimesForDate(now, latitude, longitude);
            rise = solar.sunrise;
            set = solar.sunset;
        }
    }
    if (rise < 0 || rise >= kMinutesPerDay)
        rise = 390;
    if (set < 0 || set >= kMinutesPerDay)
        set = 1110;
    const int minute =
        now ? clampMinute(g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now)) : 0;
    const bool day = rise <= set ? (minute >= rise && minute < set) : (minute >= rise || minute < set);
    return day;
}

SystemColorScheme::SystemColorScheme() {
    auto *source = g_settings_schema_source_get_default();
    if (!source)
        return;
    auto *schema = g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", true);
    if (!schema)
        return;
    settings_ = g_settings_new_full(schema, nullptr, nullptr);
    g_settings_schema_unref(schema);
}

SystemColorScheme::~SystemColorScheme() {
    if (settings_)
        g_object_unref(settings_);
}

std::string SystemColorScheme::mode() const {
    if (!settings_)
        return {};
    g_autofree gchar *value = g_settings_get_string(settings_, "color-scheme");
    if (g_strcmp0(value, "prefer-dark") == 0)
        return "dark";
    if (g_strcmp0(value, "prefer-light") == 0)
        return "light";
    return {};
}
