.pragma library

// Lightweight settings-entry search index for the island overview launcher.
// Provides searchable entries that match setting labels and categories
// against the user's query. Each entry maps to a settings-center navigation
// target. Out-of-scope: full-text indexing of all settings content.

var settingsEntries = [
    // ── Bar ──
    { label: "Bar Height", category: "Bar", description: "Status bar height in pixels", targetCategory: "bar" },
    { label: "Max Spectrum Height", category: "Media", description: "Cap the maximum height of spectrum bars", targetCategory: "media" },
    { label: "Spectrum Gain", category: "Media", description: "Boost quiet audio spectrum bars", targetCategory: "media" },
    { label: "Spectrum Expand", category: "Media", description: "Let spectrum fill expanded island height", targetCategory: "media" },
    { label: "Bar Position", category: "Bar", description: "Top or bottom placement", targetCategory: "bar" },
    { label: "Floating", category: "Bar", description: "Enable floating bar mode", targetCategory: "bar" },
    { label: "Floating Margin", category: "Bar", description: "Edge margin when floating", targetCategory: "bar" },
    { label: "Fullscreen Auto Hide", category: "Bar", description: "Collapse the bar while a fullscreen window is up", targetCategory: "bar" },
    { label: "全屏自动隐藏", category: "Bar", description: "全屏时自动收起顶部栏", targetCategory: "bar" },
    { label: "Corner Radius", category: "Bar", description: "Bar corner rounding", targetCategory: "bar" },

    // ── Appearance ──
    { label: "Wallpaper Path", category: "Appearance", description: "Custom wallpaper image path", targetCategory: "appearance" },
    { label: "Color Scheme", category: "Appearance", description: "Auto, dark, or light mode", targetCategory: "appearance" },
    { label: "Auto Mode", category: "Appearance", description: "Follow time or system theme in auto mode", targetCategory: "appearance" },
    { label: "Auto Sunrise", category: "Appearance", description: "Time to switch to light mode (HH:MM)", targetCategory: "appearance" },
    { label: "Auto Sunset", category: "Appearance", description: "Time to switch to dark mode (HH:MM)", targetCategory: "appearance" },
    { label: "Theme Template", category: "Appearance", description: "Wallpaper palette scheme type per template preview", targetCategory: "appearance" },
    { label: "Panel Opacity", category: "Appearance", description: "Panel transparency setting", targetCategory: "appearance" },
    { label: "Enable Blur", category: "Appearance", description: "Toggle background blur effects", targetCategory: "appearance" },
    { label: "Glass Highlight Width", category: "Appearance", description: "Thickness of the liquid-glass edge", targetCategory: "appearance" },
    { label: "Glass Highlight Intensity", category: "Appearance", description: "Brightness of the liquid-glass edge", targetCategory: "appearance" },
    { label: "Theme Glow Width", category: "Appearance", description: "Spread of the theme-color glass glow", targetCategory: "appearance" },
    { label: "Theme Glow Intensity", category: "Appearance", description: "Strength of the theme-color glass glow", targetCategory: "appearance" },
    { label: "Theme Adaptation", category: "Appearance", description: "Adapt glass colors to the wallpaper theme", targetCategory: "appearance" },
    { label: "Ripple Pulse", category: "Appearance", description: "Glow ring sweeping the notification card and top bar", targetCategory: "appearance" },
    { label: "Flash Glow", category: "Appearance", description: "Light around clicks, beats and indicator changes", targetCategory: "appearance" },
    { label: "Reduced Motion", category: "Appearance", description: "Disable animations manually or automatically on battery", targetCategory: "appearance" },
    { label: "减弱动效", category: "Appearance", description: "手动或使用电池时自动关闭动效与省电", targetCategory: "appearance" },
    { label: "透明终端清晰字", category: "Appearance", description: "透明背景下终端文字全亮度绘制", targetCategory: "appearance" },
    { label: "Overview Background", category: "Appearance", description: "Toggle overview background style", targetCategory: "appearance" },
    { label: "Overview Solid Color", category: "Appearance", description: "Solid color vs blurred overview", targetCategory: "appearance" },
    { label: "Overview Blur", category: "Appearance", description: "Background blur intensity", targetCategory: "appearance" },
    { label: "Overview Tint", category: "Appearance", description: "Background tint opacity", targetCategory: "appearance" },
    { label: "Screen Rounded Corners", category: "Appearance", description: "Mask the screen corners with a black bezel", targetCategory: "appearance" },
    { label: "Screen Corner Radius", category: "Appearance", description: "Bezel corner radius in pixels", targetCategory: "appearance" },

    // ── Fonts ──
    { label: "Default Font", category: "Fonts", description: "UI text font family", targetCategory: "fonts" },
    { label: "Monospace Font", category: "Fonts", description: "Monospace font for numerals", targetCategory: "fonts" },
    { label: "Default Font Scale", category: "Fonts", description: "Default font size multiplier", targetCategory: "fonts" },
    { label: "Monospace Font Scale", category: "Fonts", description: "Monospace font size multiplier", targetCategory: "fonts" },

    // ── Notifications ──
    { label: "Max Visible", category: "Notifications", description: "Maximum visible notifications", targetCategory: "notifications" },
    { label: "Low-Priority Notification Timeout", category: "Notifications", description: "Auto-dismiss delay for low urgency", targetCategory: "notifications" },
    { label: "Normal Notification Timeout", category: "Notifications", description: "Auto-dismiss delay", targetCategory: "notifications" },
    { label: "Critical Notification Timeout", category: "Notifications", description: "Auto-dismiss delay for critical urgency; 0 never expires", targetCategory: "notifications" },
    { label: "Notification Position", category: "Notifications", description: "Screen corner placement", targetCategory: "notifications" },
    { label: "Do Not Disturb", category: "Notifications", description: "Silence all notifications", targetCategory: "notifications" },
]

function search(query) {
    if (!query || query.trim().length === 0)
        return []

    var q = query.toLowerCase().trim()
    var results = []
    for (var i = 0; i < settingsEntries.length; i++) {
        var entry = settingsEntries[i]
        if (matches(entry, q))
            results.push(entry)
    }
    return results
}

function allEntries() {
    return settingsEntries
}

function matches(entry, query) {
    if (!entry || !query || query.trim().length === 0)
        return false

    var q = query.toLowerCase().trim()
    return entry.label.toLowerCase().includes(q) || entry.category.toLowerCase().includes(q)
}
