import QtQuick
import "../../services" as Services

// Present the supported top-bar settings as one flat section block.
LazerSettingsSection {
    id: root
    property var settingsObject: null
    property var saveCallback: null
    property var defaults: ({})
    property var resetCallback: null
    title: Services.Tr.q("settings.bar")

    property alias heightSlider: heightSliderControl
    property alias positionChoice: positionChoiceControl
    property alias floatingToggle: floatingToggleControl
    property alias floatingMarginSlider: floatingMarginSliderControl
    property alias floatingMarginRow: floatingMarginRow
    property alias cornerRadiusSlider: cornerRadiusSliderControl
    property alias autoHideFullscreenToggle: autoHideFullscreenToggleControl
    property alias autoHideFullscreenRow: autoHideFullscreenRow
    property alias heightRow: heightRow

    function save() { if (root.saveCallback) root.saveCallback() }

    // Restore one key to its injected default through the host reset path.
    function resetKey(key) {
        if (root.resetCallback && root.defaults && (key in root.defaults))
            root.resetCallback(key, root.defaults[key])
    }

    function defaultOf(key) {
        return root.defaults && (key in root.defaults) ? root.defaults[key] : undefined
    }

    function normalizePosition(value) {
        return value === "bottom" ? "bottom" : "top"
    }

    LazerSettingsRow {
        id: heightRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.bar.height"); descriptionText: Services.Tr.q("settings.bar.height.description")
        defaultValue: root.defaultOf("height")
        currentValue: root.settingsObject ? root.settingsObject.height : null
        resetCallback: function() { root.resetKey("height") }
        LazerSettingsSlider { id: heightSliderControl; from: 40; to: 64; stepSize: 1; defaultValue: root.defaultOf("height"); value: root.settingsObject ? root.settingsObject.height : 48; onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.height = Math.round(Math.max(40, Math.min(64, value))); root.save() } } }
    }
    LazerSettingsRow {
        id: positionRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.bar.position")
        defaultValue: root.defaultOf("position")
        currentValue: positionChoiceControl.currentValue
        resetCallback: function() { root.resetKey("position") }
        LazerSettingsChoice { id: positionChoiceControl; model: [{ value: "top", label: Services.Tr.q("settings.bar.position.top") }, { value: "bottom", label: Services.Tr.q("settings.bar.position.bottom") }]; currentValue: root.normalizePosition(root.settingsObject ? root.settingsObject.position : "top"); onValueSelected: function(value) { if (root.settingsObject && (value === "top" || value === "bottom")) { root.settingsObject.position = value; root.save() } } }
    }
    LazerSettingsRow {
        id: floatingRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.bar.floating")
        defaultValue: root.defaultOf("floating")
        currentValue: root.settingsObject ? root.settingsObject.floating : null
        resetCallback: function() { root.resetKey("floating") }
        LazerSettingsToggle { id: floatingToggleControl; checked: root.settingsObject ? root.settingsObject.floating : false; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.floating = value; root.save() } } }
    }
    LazerSettingsRow {
        id: floatingMarginRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? root.settingsObject.floating : false
        footerText: root.settingsObject && root.settingsObject.floating ? "" : Services.Tr.q("settings.bar.floatingMargin.blocked")
        labelText: Services.Tr.q("settings.bar.floatingMargin"); descriptionText: Services.Tr.q("settings.bar.floatingMargin.description")
        defaultValue: root.defaultOf("floatingMargin")
        currentValue: root.settingsObject ? root.settingsObject.floatingMargin : null
        resetCallback: function() { root.resetKey("floatingMargin") }
        LazerSettingsSlider { id: floatingMarginSliderControl; from: 0; to: 24; stepSize: 1; defaultValue: root.defaultOf("floatingMargin"); value: root.settingsObject ? root.settingsObject.floatingMargin : 4; onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.floatingMargin = Math.round(Math.max(0, Math.min(24, value))); root.save() } } }
    }
    LazerSettingsRow {
        id: cornerRadiusRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.bar.cornerRadius"); descriptionText: Services.Tr.q("settings.bar.cornerRadius.description")
        defaultValue: root.defaultOf("cornerRadius")
        currentValue: root.settingsObject ? root.settingsObject.cornerRadius : null
        resetCallback: function() { root.resetKey("cornerRadius") }
        LazerSettingsSlider { id: cornerRadiusSliderControl; from: 0; to: 24; stepSize: 1; defaultValue: root.defaultOf("cornerRadius"); value: root.settingsObject ? root.settingsObject.cornerRadius : 12; onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.cornerRadius = Math.round(Math.max(0, Math.min(24, value))); root.save() } } }
    }
    LazerSettingsRow {
        id: autoHideFullscreenRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.bar.autoHideFullscreen"); descriptionText: Services.Tr.q("settings.bar.autoHideFullscreen.description")
        defaultValue: root.defaultOf("autoHideFullscreen")
        currentValue: root.settingsObject ? root.settingsObject.autoHideFullscreen : null
        resetCallback: function() { root.resetKey("autoHideFullscreen") }
        LazerSettingsToggle { id: autoHideFullscreenToggleControl; checked: root.settingsObject ? root.settingsObject.autoHideFullscreen : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.autoHideFullscreen = value; root.save() } } }
    }
}