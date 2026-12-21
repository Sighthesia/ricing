#pragma once
#include "feedback.h"

class AppIndex;
struct NativePalette;

// Rebuild the native settings page from settings.json for a standalone desktop
// candidate. Rows expose only direct-write ConfigStore paths and keep a stable
// order so an open settings page can refresh in place.
bool refreshStandalonePreferences(AppIndex &index, const lazer::Look &look,
                                  const NativePalette *palette = nullptr);
