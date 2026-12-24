#pragma once
#include "appearance_sources.h"
#include "feedback.h"
#include "palette.h"

class AppIndex;
class ClockPlacementService;

struct StandalonePrefsContext {
    const NativePalette *palette = nullptr;
    const PaletteService *palettes = nullptr;
    const PresetCatalog *presets = nullptr;
    const FontCatalog *fonts = nullptr;
    const ClockPlacementService *clockPlacement = nullptr;
    const std::string *locationError = nullptr;
};

// Rebuild the native settings page from settings.json for a standalone desktop
// candidate. Rows expose only direct-write ConfigStore paths and keep a stable
// order so an open settings page can refresh in place.
bool refreshStandalonePreferences(AppIndex &index, const lazer::Look &look,
                                  const StandalonePrefsContext &context = {});
