import QtQuick
import Quickshell
import Quickshell.Io
import "LazerSettingsLogic.js" as Logic
import "../../services" as Services

// Theme template picker for the appearance page: one card per Material
// scheme type, each showing the wallpaper's extracted palette under that
// scheme. Previews come from ColorService's merged theme-previews.json.
Item {
    id: root

    property string searchQuery: ""
    property var settingsObject: null
    property var saveCallback: null
    property var defaults: ({})
    property var resetCallback: null

    readonly property bool matchesSearch: Logic.matchesSearch(Services.Tr.q("settings.themeScheme"), "theme scheme 主题", searchQuery)
    readonly property bool searchVisible: matchesSearch
    readonly property bool searchHidden: Logic.normalizeSearchQuery(searchQuery).length > 0 && !matchesSearch
    // The template only paints while wallpaper adaptation is on.
    readonly property bool themeActive: settingsObject ? settingsObject.themeAdaptation !== false : true

    implicitWidth: 400
    width: parent ? parent.width : implicitWidth
    readonly property real bottomPadding: 12
    readonly property real listGap: 8
    readonly property real titleBandHeight: 10 + titleText.height + 2 + descriptionText.height + 6
    implicitHeight: grid.y + grid.height + bottomPadding + listGap
    // Collapse like a search-hidden row so the section frees the space.
    height: searchHidden ? 0 : implicitHeight
    visible: !searchHidden || opacity > 0.01
    opacity: searchHidden ? 0 : 1

    Behavior on height {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
    }
    Behavior on opacity {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
    }

    // Same dark/light resolution as Color.applyColors so previews match
    // what the shell will actually apply.
    readonly property bool useLight: Services.SettingsService.effectiveColorScheme === "light"
    function paletteFor(scheme) {
        const entry = previews ? previews[scheme] : null
        if (!entry) return null
        const mode = useLight ? "light" : "dark"
        return entry[mode] || null
    }

    // Merged preview file written by ColorService.previewSchemes().
    property var previews: null
    // Card delegates in display order, exposed for tests and diagnostics.
    readonly property alias schemeCards: grid.children

    // Seat the picker title and scheme cards on one row-style card so the
    // whole template block reads as a single surface on the section.
    Rectangle {
        id: background
        z: -1
        anchors.fill: parent
        anchors.bottomMargin: listGap
        radius: 6
        color: LazerTheme.settingsCard
    }

    readonly property Item backgroundItem: background
    readonly property Item titleItem: titleText
    readonly property Item gridItem: grid

    FileView {
        id: previewsFile
        path: Quickshell.cacheDir + "/theme-previews.json"
        watchChanges: true
        printErrors: false

        onFileChanged: reloadTimer.restart()
        onLoaded: root.previews = parsePreviews(text())
        onLoadFailed: root.previews = null
    }

    // A file created after startup never fires watchChanges, so re-check
    // whenever the preview batch finishes. A wallpaper swap while the panel
    // is open starts a fresh batch for the new image.
    Connections {
        target: Services.ColorService
        function onIsPreviewingChanged() {
            if (!Services.ColorService.isPreviewing)
                reloadTimer.restart()
        }
    }

    Connections {
        target: Services.SettingsService.appearance
        function onWallpaperPathChanged() {
            Services.ColorService.previewSchemes()
        }
    }

    function parsePreviews(raw) {
        try { return JSON.parse(raw) } catch (e) { return null }
    }

    Timer {
        id: reloadTimer
        interval: 200
        onTriggered: previewsFile.reload()
    }

    Text {
        id: titleText
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.top: parent.top
        anchors.topMargin: 10
        text: Services.Tr.q("settings.themeScheme")
        color: LazerTheme.textMuted
        font.pixelSize: 11
    }

    Text {
        id: descriptionText
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.top: titleText.bottom
        anchors.topMargin: 2
        text: root.themeActive ? "" : Services.Tr.q("settings.themeScheme.blocked")
        color: LazerTheme.textMuted
        font.pixelSize: 10
        opacity: 0.85
    }

    readonly property Item descriptionItem: descriptionText

    Grid {
        id: grid
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.top: descriptionText.bottom
        anchors.topMargin: 6
        columns: 4
        columnSpacing: 6
        rowSpacing: 6
        opacity: root.themeActive ? 1 : 0.55

        Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

        Repeater {
            model: Services.ColorService.schemeTypes

            Item {
                id: card
                required property string modelData
                readonly property var schemePalette: paletteFor(modelData)
                readonly property bool selected:
                    (settingsObject ? settingsObject.themeScheme : "") === modelData
                readonly property bool hovered: hover.hovered
                // True while the shell palette for this template is being
                // regenerated by the extraction script (cache miss path).
                readonly property bool busy:
                    Services.ColorService.isExtracting
                    && Services.ColorService.pendingScheme === modelData

                width: (grid.width - grid.columnSpacing * 3) / 4
                height: 64
                opacity: busy ? 0.55 : 1
                Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

                // Card surface with the standard hover swap.
                Rectangle {
                    id: surface
                    anchors.fill: parent
                    radius: LazerTheme.settingsControlRadius
                    color: card.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsCard
                    border.width: 1
                    border.color: card.selected ? LazerTheme.settingsAccent : "transparent"
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                // Swatch strip: primary / tertiary / surface / container steps.
                Rectangle {
                    id: swatchStrip
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 5
                    height: 30
                    radius: 3
                    clip: true
                    color: schemePalette ? schemePalette.surface : LazerTheme.settingsSection

                    Row {
                        anchors.fill: parent
                        Repeater {
                            model: [
                                schemePalette ? schemePalette.primary : "",
                                schemePalette ? schemePalette.tertiary : "",
                                schemePalette ? schemePalette.surface_container_high : "",
                                schemePalette ? schemePalette.outline : "",
                            ]
                            Rectangle {
                                required property string modelData
                                width: swatchStrip.width / 4
                                height: parent.height
                                color: modelData !== "" ? modelData : LazerTheme.settingsToggleOff
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }
                }

                // Busy marker while the script regenerates this template's
                // palette: a spinning accent square over the dimmed swatches.
                Rectangle {
                    visible: card.busy
                    anchors.centerIn: swatchStrip
                    width: 12
                    height: 12
                    color: LazerTheme.settingsAccent

                    RotationAnimation on rotation {
                        running: card.busy && !MotionTokens.reducedMotion
                        loops: Animation.Infinite
                        from: 0
                        to: 360
                        duration: MotionTokens.slow * 4
                    }
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 4
                    text: schemeLabel(card.modelData)
                    color: card.selected ? LazerTheme.settingsAccent : LazerTheme.textPrimary
                    font.pixelSize: 10
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                // Focus-style selection ring drawn above the surface border.
                Rectangle {
                    visible: card.selected
                    anchors.fill: parent
                    radius: surface.radius
                    color: "transparent"
                    border.width: 1.5
                    border.color: LazerTheme.settingsAccent
                }

                HoverHandler { id: hover }

                TapHandler {
                    onTapped: card.selectScheme()
                }

                // Unified click flash overlay per the settings-panel recipe.
                ClickFlash {
                    id: flash
                    anchors.fill: parent
                    radius: surface.radius
                }


                function selectScheme() {
                    if (!settingsObject || settingsObject.themeScheme === modelData) return
                    flash.restart()
                    settingsObject.themeScheme = modelData
                    if (saveCallback) saveCallback()
                }
            }
        }
    }

    function schemeLabel(scheme) {
        const keys = {
            "tonal-spot": "settings.themeScheme.tonalSpot",
            "content": "settings.themeScheme.content",
            "fruit-salad": "settings.themeScheme.fruitSalad",
            "rainbow": "settings.themeScheme.rainbow",
            "monochrome": "settings.themeScheme.monochrome",
            "vibrant": "settings.themeScheme.vibrant",
            "faithful": "settings.themeScheme.faithful",
            "muted": "settings.themeScheme.muted",
        }
        return keys[scheme] ? Services.Tr.q(keys[scheme]) : scheme
    }

    // Restore-to-default support consistent with sibling rows.
    function resetKey(key) {
        if (resetCallback && defaults && (key in defaults))
            resetCallback(key, defaults[key])
    }
}
