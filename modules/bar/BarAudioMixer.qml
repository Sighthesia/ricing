import QtQuick
import "../lazerbar"
import "../../services/volume/VolumeLogic.js" as VolumeLogic
import "../../services" as Services

// Per-application mixer for the volume panel: one row per playback stream with
// its own level, mute and output route.
//
// The route control replaces the list in place instead of opening a floating
// menu. A dropdown here would have to escape the popup's own input region and
// would land on the same layer-shell surface that already owns this pixels -
// two surfaces fighting over one region, or one clipped by the panel. Swapping
// the section's body keeps everything inside the surface that is already there.
//
// The list does not scroll here: the popup's one Flickable owns the scroll for
// the whole body, so every row is rendered and the page moves as one surface.
//
// Every service call arrives as an injected function so this file stays free of
// `services/` imports and drives itself from the calls it is handed.
Item {
    id: root

    property var streams: []
    property var sinks: []
    property var defaultSink: null

    // Service seams.
    property var appNameOf: null
    property var mediaNameOf: null
    property var levelOf: null
    property var mutedOf: null
    property var routeLabelOf: null
    property var routeSinkIdOf: null
    property var streamVolumeSink: null
    property var streamMuteSink: null
    property var routeMoveSink: null

    // "mixer" lists the applications; "route" picks an output for one of them.
    readonly property bool routeMode: routeTarget !== null
    property var routeTarget: null

    readonly property int rowHeight: 48
    readonly property int rowGap: 4
    readonly property int headerHeight: 16
    readonly property int headerGap: 6
    // Room the header's trailing rule keeps for itself, so the title can size
    // itself without measuring the rule (which is positioned after it).
    readonly property int headerRuleReserve: 44
    // 10px inset, no glyph column - the same text line as the device rows. Rows
    // carry no application icon: the mute button on the right is the one glyph
    // here, and a second speaker beside it said the same thing twice.
    readonly property int cardPadding: 10
    readonly property int glyphSize: 14
    readonly property int textLeft: cardPadding
    readonly property int muteSize: 24
    readonly property int routeChipWidth: 104
    readonly property int routeChipHeight: 22
    readonly property int valueTextWidth: 30
    // The name column is capped so a long application name cannot push the
    // mute button off the row.
    readonly property real nameColumnRatio: 0.62

    readonly property int listCount: routeMode ? (root.sinks ? root.sinks.length : 0)
                                               : (root.streams ? root.streams.length : 0)
    readonly property int listContentHeight: listCount > 0
        ? listCount * rowHeight + (listCount - 1) * rowGap
        : 0
    readonly property int emptyLineHeight: listCount === 0 ? 18 : 0

    implicitWidth: 320
    implicitHeight: headerHeight + (listContentHeight > 0
        ? headerGap + listContentHeight
        : (emptyLineHeight > 0 ? headerGap + emptyLineHeight : 0))
    height: implicitHeight

    function headerTitle() {
        if (!routeMode)
            return Services.Tr.q("popup.audio.applications")
        var name = typeof root.appNameOf === "function" ? root.appNameOf(routeTarget) : ""
        return name === "" ? Services.Tr.q("popup.audio.output")
                           : Services.Tr.q("popup.audio.outputFor", { name: name })
    }

    function emptyLabel() {
        if (routeMode)
            return Services.Tr.q("popup.audio.noOutputDevices")
        return Services.Tr.q("popup.audio.nothingPlaying")
    }

    // Route label for one stream; empty means the route has not been read yet,
    // which the chip renders as unavailable rather than as "Default".
    function routeText(stream) {
        if (typeof root.routeLabelOf !== "function")
            return ""
        return root.routeLabelOf(stream)
    }

    // Sink id the stream is routed to, or null while the route is unread.
    function routeSinkId(stream) {
        if (typeof root.routeSinkIdOf !== "function")
            return null
        var id = root.routeSinkIdOf(stream)
        return id === undefined ? null : id
    }

    // The run every sink label shares, hoisted off the route chips for the same
    // reason the device list hoists it off its rows.
    readonly property string sharedSinkPrefix: {
        var labels = []
        var list = root.sinks || []
        for (var i = 0; i < list.length; i += 1)
            labels.push(root.sinkLabel(list[i]))
        return VolumeLogic.sharedLabelPrefix(labels)
    }

    function openRoutePicker(stream) {
        if (routeText(stream) === "")
            return
        root.routeTarget = stream
    }

    function closeRoutePicker() {
        root.routeTarget = null
    }

    function sinkLabel(device) {
        if (!device)
            return ""
        var desc = device.description == null ? "" : String(device.description).trim()
        if (desc !== "")
            return desc
        return device.name == null ? "" : String(device.name)
    }

    // Section header. In route mode it doubles as the way back, so the picker
    // never strands the user in a list with no exit.
    Item {
        id: mixerHeader
        objectName: "mixerHeader"
        width: parent.width
        height: root.headerHeight

        // Laid out by hand rather than with a Row, for the same reason as the device
        // list's header: a positioner writes its children's `y`, so
        // `anchors.verticalCenter` on those same children fights it for the same
        // property, and Qt reports a `polish() loop` on every panel open.

        // Back affordance, present only while the route picker is showing -
        // and a pointer rather than a speaker, so it never reads as a second
        // copy of the mute button sitting right below it.
        BarIcon {
            id: mixerBackChevron
            objectName: "mixerBackChevron"
            x: 0
            y: Math.round((mixerHeader.height - height) / 2)
            width: 12
            height: 12
            visible: root.routeMode
            source: "../lazerbar/icons/chevron-left.svg"
            tint: LazerTheme.textMuted
        }

        // Small 14-degree section slash shown in default mixer mode.
        Rectangle {
            id: mixerSectionSlash
            visible: !root.routeMode
            x: 2
            y: Math.round((mixerHeader.height - height) / 2)
            width: 2.5
            height: 11
            radius: 1.25
            antialiasing: true
            color: LazerTheme.accentColor
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * mixerSectionSlash.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }
        }

        Text {
            id: mixerHeaderTitle
            objectName: "mixerHeaderTitle"
            x: mixerBackChevron.visible ? mixerBackChevron.x + mixerBackChevron.width + 6 : 10
            y: Math.round((mixerHeader.height - height) / 2)
            width: Math.max(0, Math.min(implicitWidth,
                mixerHeader.width - x - root.headerRuleReserve))
            text: root.headerTitle()
            color: LazerTheme.settingsNavInactive
            font.pixelSize: 11
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        Rectangle {
            objectName: "mixerHeaderRule"
            x: mixerHeaderTitle.x + mixerHeaderTitle.width + 8
            width: Math.max(0, mixerHeader.width - x)
            y: Math.round((mixerHeader.height - height) / 2)
            height: 1
            color: LazerTheme.divider
            opacity: 0.7
        }

        function goBack() { root.closeRoutePicker() }

        HoverHandler {
            id: headerHover
            enabled: root.routeMode
        }
        TapHandler {
            objectName: "mixerHeaderTap"
            enabled: root.routeMode
            onTapped: mixerHeader.goBack()
        }
    }

    // Empty-state line. "Nothing is playing" is a claim about the graph, not
    // about a search, so it is safe to state outright.
    Text {
        id: mixerEmptyText
        objectName: "mixerEmptyText"
        width: parent.width
        height: root.emptyLineHeight
        visible: root.emptyLineHeight > 0
        y: root.headerHeight + root.headerGap
        verticalAlignment: Text.AlignVCenter
        text: root.emptyLabel()
        color: LazerTheme.textMuted
        font.pixelSize: 11
        elide: Text.ElideRight
    }

    // Application rows, all of them: the popup's single Flickable scrolls the
    // body, so nothing here owns a viewport or clips.
    Column {
        id: mixerRowColumn
        objectName: "mixerList"
        width: parent.width
        height: root.listContentHeight
        visible: root.listContentHeight > 0
        y: root.headerHeight + root.headerGap
        spacing: root.rowGap

        Repeater {
            model: root.routeMode ? (root.sinks || []) : (root.streams || [])
            delegate: root.routeMode ? sinkPickerDelegate : streamRowDelegate
        }
    }

    // One application, on a fixed two-line grid:
    //
    //   [glyph] Application - what it is playing            [mute]
    //   [========== level ==========]  100%   [output: Device]
    //
    // Identity reads first and the controls sit on the second line, so the two
    // never compete for the same pixels. The earlier arrangement ran the media
    // name under the slider and the route chip across the slider's right end -
    // three overlapping boxes on a 344px row, which measured as media 26..304,
    // slider 148..278, chip 222..310. Everything is laid out from both edges of
    // the row now, and nothing overlaps by construction.
    Component {
        id: streamRowDelegate

        Rectangle {
            id: streamRow

            required property var modelData
            required property int index

            // A stream that quits while the panel is open makes the model hand
            // this delegate an undefined role for a frame. Every derived read is
            // gated on `valid` so that frame paints an empty card instead of
            // logging a property warning per field.
            readonly property bool valid: streamRow.modelData !== undefined && streamRow.modelData !== null
            readonly property bool muted: streamRow.valid
                && typeof root.mutedOf === "function" && root.mutedOf(streamRow.modelData)
            readonly property real level: streamRow.valid
                && typeof root.levelOf === "function" ? root.levelOf(streamRow.modelData) : 0
            readonly property string mediaText: streamRow.valid
                && typeof root.mediaNameOf === "function" ? root.mediaNameOf(streamRow.modelData) : ""
            readonly property string routeText: streamRow.valid ? root.routeText(streamRow.modelData) : ""
            // Chip copy with the shared hardware prefix trimmed; the trimmer
            // falls back to the full label when nothing can be removed.
            readonly property string routeChipText: streamRow.valid
                ? VolumeLogic.trimLabelPrefix(root.routeText(streamRow.modelData), root.sharedSinkPrefix)
                : ""

            objectName: "mixerRow" + streamRow.index
            width: root.width
            height: root.rowHeight
            radius: 6
            color: streamRowHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

            HoverHandler { id: streamRowHover }

            // Identity: the application name, then what it is playing after a
            // muted separator. The media half is elidable and the name is capped,
            // so a long title degrades the secondary text rather than the primary
            // one or the mute button.
            Text {
                id: mixerAppName
                objectName: "mixerAppName"
                x: root.textLeft
                y: 6
                height: 14
                width: Math.min(implicitWidth, (mixerMute.x - root.textLeft - 8) * root.nameColumnRatio)
                verticalAlignment: Text.AlignVCenter
                text: streamRow.valid && typeof root.appNameOf === "function"
                    ? root.appNameOf(streamRow.modelData) : ""
                color: LazerTheme.textPrimary
                font.pixelSize: 11
                font.bold: true
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            Text {
                objectName: "mixerMediaName"
                x: mixerAppName.x + mixerAppName.width + 6
                y: 6
                height: 14
                width: Math.max(0, mixerMute.x - x - 6)
                visible: width > 12
                verticalAlignment: Text.AlignVCenter
                text: streamRow.mediaText
                color: LazerTheme.textMuted
                font.pixelSize: 11
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            // Per-application mute. A glyph button rather than a toggle switch:
            // the row already carries a slider, and a second control shape on one
            // row reads as two competing settings.
            LazerSettingsActionButton {
                id: mixerMute
                objectName: "mixerMuteButton"
                x: streamRow.width - root.cardPadding - root.muteSize
                y: 1
                width: root.muteSize
                height: root.muteSize
                iconSource: Qt.resolvedUrl("icons/" + (streamRow.muted ? "volume-muted.svg" : "volume.svg"))
                iconSize: root.glyphSize
                iconColor: streamRow.muted ? LazerTheme.settingsAccent : LazerTheme.textMuted
                accessibleName: streamRow.muted ? Services.Tr.q("cc.media.unmute") : Services.Tr.q("cc.media.mute")
                onActivated: {
                    if (streamRow.valid && typeof root.streamMuteSink === "function")
                        root.streamMuteSink(streamRow.modelData)
                }
            }

            // Where this application's audio is going. On the control line, next
            // to the level it is acting on, rather than on the identity line
            // where it read as a subtitle for the application. An unread route
            // disables the chip rather than showing a device it cannot vouch for.
            Rectangle {
                id: routeChip
                objectName: "mixerRouteChip"
                x: streamRow.width - root.cardPadding - root.routeChipWidth
                y: 24
                width: root.routeChipWidth
                height: root.routeChipHeight
                radius: 5
                enabled: streamRow.routeText !== ""
                opacity: enabled ? 1 : LazerTheme.settingsDisabledAlpha
                color: routeChipHover.hovered ? LazerTheme.settingsMenuHover : "transparent"

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

                // A chevron rather than a speaker: the chip names where this audio
                // goes, and repeating the speaker glyph the mute button already
                // uses two inches away said the same thing twice. A pointer is
                // also the shape osu reserves for direction, so it reads as
                // "routes to" without needing the word.
                //
                // Explicit x rather than a Row: a positioner writes its children's
                // `y`, so `anchors.verticalCenter` inside one fights it for the
                // same property and Qt reports a `polish() loop` on every open.
                BarIcon {
                    id: routeChipGlyph
                    objectName: "mixerRouteGlyph"
                    x: 5
                    y: Math.round((routeChip.height - height) / 2)
                    width: 9
                    height: 9
                    source: "../lazerbar/icons/chevron-right.svg"
                    tint: LazerTheme.textMuted
                }

                Text {
                    objectName: "mixerRouteLabel"
                    x: routeChipGlyph.x + routeChipGlyph.width + 4
                    y: Math.round((routeChip.height - height) / 2)
                    width: Math.max(0, routeChip.width - x - 5)
                    // An unread route is stated as such. Naming the default
                    // device here would be a claim the panel cannot back yet.
                    text: streamRow.routeChipText === "" ? "Reading…" : streamRow.routeChipText
                    color: LazerTheme.textMuted
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignRight
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                function openPicker() { root.openRoutePicker(streamRow.modelData) }

                HoverHandler { id: routeChipHover; enabled: routeChip.enabled }
                TapHandler {
                    objectName: "mixerRouteTap" + streamRow.index
                    enabled: routeChip.enabled
                    onTapped: routeChip.openPicker()
                }
            }

            // Level readout, then the slider to its left - both pinned to the
            // route chip so the number can never be pushed off the row.
            Text {
                id: mixerPercent
                objectName: "mixerLevelText"
                x: routeChip.x - 8 - root.valueTextWidth
                y: 28
                width: root.valueTextWidth
                height: 13
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignRight
                text: streamRow.valid ? Math.round(streamRow.level * 100) + "%" : ""
                color: streamRow.muted ? LazerTheme.textMuted : LazerTheme.textPrimary
                font.pixelSize: 10
            }

            LazerSettingsSlider {
                id: mixerSlider
                objectName: "mixerSlider" + streamRow.index
                x: root.cardPadding
                y: 24
                // The settings slider's own width binding falls back to its 220px
                // implicit width, so an explicit width is what sizes it here.
                width: Math.max(60, mixerPercent.x - root.cardPadding - 8)
                // The settings slider is built for a 30px settings row; a mixer
                // row is denser, so the trough is shortened rather than a second
                // slider component being invented for this one place.
                height: 20
                from: 0
                to: 100
                stepSize: 1
                suffix: "%"
                accessibleName: streamRow.valid && typeof root.appNameOf === "function"
                    ? root.appNameOf(streamRow.modelData) : ""
                value: streamRow.valid ? Math.round(streamRow.level * 100) : 0
                onValueModified: function (next) {
                    if (streamRow.valid && typeof root.streamVolumeSink === "function")
                        root.streamVolumeSink(streamRow.modelData, Math.max(0, Math.min(1, Number(next) / 100)))
                }
            }

            // Keep the application card's hover emphasis consistent with the master control cards.
            Rectangle {
                objectName: "mixerRowHighlight"
                anchors.fill: parent
                radius: streamRow.radius
                color: "transparent"
                border.width: streamRowHover.hovered ? 1.5 : 0
                border.color: streamRowHover.hovered ? LazerTheme.settingsAccent : LazerTheme.shade(LazerTheme.settingsAccent, 0)
                enabled: false

                Behavior on border.width {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast }
                }
                Behavior on border.color {
                    enabled: !MotionTokens.reducedMotion
                    ColorAnimation { duration: MotionTokens.fast }
                }
            }
        }
    }

    // Output picker for the application the mixer is currently routing. Same
    // row metrics and the same selection band as the device list, so the two
    // pickers read as one control used twice.
    Component {
        id: sinkPickerDelegate

        LazerSelectableRow {
            id: pickerRow

            required property var modelData
            required property int index

            // A device unplugged while the picker is open hands this delegate an
            // undefined role for a frame; gate every derived read the same way
            // the stream row does.
            readonly property bool valid: pickerRow.modelData !== undefined && pickerRow.modelData !== null
            readonly property bool isDefault: pickerRow.valid
                && root.defaultSink !== null
                && root.defaultSink !== undefined
                && pickerRow.modelData.id === root.defaultSink.id

            objectName: "mixerSinkRow" + pickerRow.index
            width: root.width
            height: root.rowHeight
            // Selection by sink id: the label is trimmed for display and can
            // collide between two devices, so the identity is compared where
            // the route read can supply one. A route that has not resolved an
            // id falls back to the label, and an empty label never matches.
            selected: {
                if (!pickerRow.valid)
                    return false
                var routedId = root.routeSinkId(root.routeTarget)
                if (routedId !== null)
                    return pickerRow.modelData.id === routedId
                var routedText = root.routeText(root.routeTarget)
                return routedText !== "" && routedText === root.sinkLabel(pickerRow.modelData)
            }
            labelText: pickerRow.valid ? root.sinkLabel(pickerRow.modelData) : ""
            nameObjectName: "mixerSinkName"
            stateText: {
                if (pickerRow.selected)
                    return Services.Tr.q("popup.audio.current")
                if (pickerRow.isDefault)
                    return Services.Tr.q("popup.audio.systemDefault")
                return ""
            }
            stateObjectName: "mixerSinkState"
            stateColor: pickerRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
            selectedBarObjectName: "mixerSinkSelectedBar"
            onActivated: {
                if (pickerRow.valid && typeof root.routeMoveSink === "function")
                    root.routeMoveSink(root.routeTarget, pickerRow.modelData)
                // Return to the mixer either way: a refused move must not leave
                // the user staring at a list that did nothing.
                root.closeRoutePicker()
            }
        }
    }
}
