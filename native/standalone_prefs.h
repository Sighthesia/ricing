#pragma once
#include "appearance_sources.h"
#include "feedback.h"
#include "palette.h"

class AppIndex;
class ClockPlacementService;
class WallpaperCatalog;

struct StandalonePrefsContext {
    const NativePalette *palette = nullptr;
    const PaletteService *palettes = nullptr;
    const PresetCatalog *presets = nullptr;
    const FontCatalog *fonts = nullptr;
    const ClockPlacementService *clockPlacement = nullptr;
    const WallpaperCatalog *wallpaperCatalog = nullptr;
    const std::string *locationError = nullptr;
    const std::string *wallpaperPathError = nullptr;
    const std::string *wallpaperDirError = nullptr;
    const std::string *screenshotDirError = nullptr;
    std::string ocrStatusNote;
    std::vector<std::string> ocrAvailableLangs;
    float outputWidth = 0.f;
    float outputHeight = 0.f;
    int wallpaperSourceWidth = 0;
    int wallpaperSourceHeight = 0;
    int parallaxCol = 1;
    int parallaxColCount = 1;
    int parallaxWs = 1;
    int parallaxWsCount = 1;
    bool reducedMotion = false;
    Color floorColor = hex("#1c1b1f");
};

// Rebuild the native settings page from settings.json for a standalone desktop
// candidate. Rows expose only direct-write ConfigStore paths and keep a stable
// order so an open settings page can refresh in place.
bool refreshStandalonePreferences(AppIndex &index, const lazer::Look &look,
                                  const StandalonePrefsContext &context = {});
