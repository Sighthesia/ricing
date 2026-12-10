import QtQuick
import "../lazerbar"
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
// Every service call arrives as an injected function so this file stays free of
// `services/` imports and drives itself from the calls it is handed.
Item {
    id: root

    property var streams: []
    property var sinks: []
    property var defaultSink: null
    // <= 0 lets the outer scroll container own scrolling without nesting.
    property int maxVisibleRows: 0
    property bool showHeader: true

    // Service seams.
    property var appNameOf: null
    property var mediaNameOf: null
    property var levelOf: null
    property var mutedOf: null
    property var routeLabelOf: null
    property var streamVolumeSink: null
    property var streamMuteSink: null
    property var routeMoveSink: null

    // "mixer" lists the applications; "route" picks an output for one of them.
    readonly property bool routeMode: routeTarget !== null
    property var routeTarget: null
    // Retained target while the route drawer slides back out so the header and
    // selected row do not go blank mid-transition.
    property var _displayRouteTarget: null
    property real _routeFromHeight: 0
    property bool _routeSwapActive: false
    property real routeSlideProgress: 1
    property int routeSlideSign: 1
    readonly property real routeSlideDistance: Math.max(mixerPageHost.width, 260)

    readonly property int streamRowHeight: 54
    readonly property int sinkRowHeight: 38
    readonly property int rowGap: 4
    readonly property int headerHeight: 16
    readonly property int routeHeaderHeight: 24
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
    readonly property int muteSize: 20
    readonly property int routeChipMaxWidth: 112
    readonly property int valueTextWidth: 34
    // The name column is capped so a long application name cannot push the
    // route chip or mute button off the row.
    readonly property real nameColumnRatio: 0.62

    readonly property int streamsCount: root.streams ? root.streams.length : 0
    readonly property int streamsViewportRows: maxVisibleRows > 0 ? Math.min(streamsCount, maxVisibleRows) : streamsCount
    readonly property int streamsContentHeight: streamsCount > 0
        ? streamsCount * streamRowHeight + (streamsCount - 1) * rowGap : 0
    readonly property int streamsViewportHeight: streamsViewportRows > 0
        ? streamsViewportRows * streamRowHeight + (streamsViewportRows - 1) * rowGap : 0
    readonly property int streamsEmptyHeight: streamsViewportHeight === 0 ? 28 : 0
    readonly property int streamsPageHeight: (root.showHeader ? headerHeight + headerGap : 0)
        + (streamsViewportHeight > 0 ? streamsViewportHeight : streamsEmptyHeight)

    readonly property int sinksCount: root.sinks ? root.sinks.length : 0
    readonly property int sinksViewportRows: maxVisibleRows > 0 ? Math.min(sinksCount, maxVisibleRows) : sinksCount
    readonly property int sinksContentHeight: sinksCount > 0
        ? sinksCount * sinkRowHeight + (sinksCount - 1) * rowGap : 0
    readonly property int sinksViewportHeight: sinksViewportRows > 0
        ? sinksViewportRows * sinkRowHeight + (sinksViewportRows - 1) * rowGap : 0
    readonly property int sinksEmptyHeight: sinksViewportHeight === 0 ? 28 : 0
    readonly property int routePageHeight: routeHeaderHeight + headerGap
        + (sinksViewportHeight > 0 ? sinksViewportHeight : sinksEmptyHeight)

    readonly property real activePageHeight: root.routeMode ? root.routePageHeight : root.streamsPageHeight
    readonly property real pageClipHeight: !root._routeSwapActive
        ? root.activePageHeight
        : root._routeFromHeight + (root.activePageHeight - root._routeFromHeight) * root.routeSlideProgress

    implicitWidth: 320
    implicitHeight: root.pageClipHeight
    height: implicitHeight

    function routeHeaderTitle() {
        var target = root.routeTarget || root._displayRouteTarget
        var name = target && typeof root.appNameOf === "function" ? root.appNameOf(target) : ""
        return name === "" ? Services.Tr.q("popup.audio.output")
                           : Services.Tr.q("popup.audio.outputFor", { name: name })
    }

    // Route label for one stream; empty means the route has not been read yet,
    // which the chip renders as unavailable rather than as "Default".
    function routeText(stream) {
        if (typeof root.routeLabelOf !== "function")
            return ""
        return root.routeLabelOf(stream)
    }

    function openRoutePicker(stream) {
        if (routeText(stream) === "")
            return
        if (root.routeMode && root.routeTarget === stream && !root._routeSwapActive)
            return
        if (root.routeSlideProgress < 1) {
            routeSlideMotion.stop()
            root.routeSlideProgress = 1
        }
        root._routeFromHeight = root.pageClipHeight
        root._displayRouteTarget = stream
        root.routeSlideSign = 1
        if (MotionTokens.reducedMotion) {
            root._routeSwapActive = false
            root.routeTarget = stream
            root.routeSlideProgress = 1
            return
        }
        root._routeSwapActive = true
        root.routeSlideProgress = 0
        root.routeTarget = stream
        routeSlideMotion.restart()
    }

    function closeRoutePicker() {
        if (!root.routeMode && !root._routeSwapActive)
            return
        if (root.routeSlideProgress < 1) {
            routeSlideMotion.stop()
            root.routeSlideProgress = 1
        }
        root._routeFromHeight = root.pageClipHeight
        root.routeSlideSign = -1
        if (MotionTokens.reducedMotion) {
            root._routeSwapActive = false
            root.routeTarget = null
            root._displayRouteTarget = null
            root.routeSlideProgress = 1
            return
        }
        root._routeSwapActive = true
        root.routeSlideProgress = 0
        root.routeTarget = null
        routeSlideMotion.restart()
    }

    function resetRoutePickerImmediate() {
        routeSlideMotion.stop()
        root._routeSwapActive = false
        root.routeTarget = null
        root._displayRouteTarget = null
        root.routeSlideProgress = 1
    }

    function sinkLabel(device) {
        if (!device)
            return ""
        var desc = device.description == null ? "" : String(device.description).trim()
        if (desc !== "")
            return desc
        return device.name == null ? "" : String(device.name)
    }

    // Clipped drawer host sliding between the per-app list and the route picker.
    Item {
        id: mixerPageHost
        width: parent.width
        height: root.pageClipHeight
        clip: true

        NumberAnimation {
            id: routeSlideMotion
            target: root
            property: "routeSlideProgress"
            from: 0
            to: 1
            duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
            easing.type: Easing.OutCubic
            onFinished: {
                if (root.routeSlideProgress >= 1) {
                    root._routeSwapActive = false
                    if (!root.routeMode)
                        root._displayRouteTarget = null
                }
            }
        }

        // Default mixer page: optional section header + per-application rows.
        Item {
            id: streamsPage
            width: mixerPageHost.width
            height: root.streamsPageHeight
            y: 0
            x: !root.routeMode
                ? root.routeSlideSign * root.routeSlideDistance * (1 - root.routeSlideProgress)
                : -root.routeSlideSign * root.routeSlideDistance * root.routeSlideProgress
            opacity: !root.routeMode ? root.routeSlideProgress : (1 - root.routeSlideProgress)
            visible: !root.routeMode || root._routeSwapActive
            enabled: !root.routeMode

            Item {
                id: mixerStaticHeader
                width: parent.width
                height: root.showHeader ? root.headerHeight : 0
                visible: root.showHeader

                Rectangle {
                    id: mixerSectionSlash
                    x: 2
                    y: Math.round((mixerStaticHeader.height - height) / 2)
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
                    id: mixerStaticTitle
                    x: 10
                    y: Math.round((mixerStaticHeader.height - height) / 2)
                    width: Math.max(0, Math.min(implicitWidth, mixerStaticHeader.width - x - root.headerRuleReserve))
                    text: Services.Tr.q("popup.audio.applications")
                    color: LazerTheme.settingsNavInactive
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }

                Rectangle {
                    x: mixerStaticTitle.x + mixerStaticTitle.width + 8
                    width: Math.max(0, mixerStaticHeader.width - x)
                    y: Math.round((mixerStaticHeader.height - height) / 2)
                    height: 1
                    color: LazerTheme.divider
                    opacity: 0.7
                }
            }

            Text {
                id: mixerEmptyText
                objectName: "mixerEmptyText"
                width: parent.width
                height: root.streamsEmptyHeight
                visible: root.streamsEmptyHeight > 0
                y: root.showHeader ? root.headerHeight + root.headerGap : 0
                horizontalAlignment: root.showHeader ? Text.AlignLeft : Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: Services.Tr.q("popup.audio.nothingPlaying")
                color: LazerTheme.textMuted
                font.pixelSize: 11
                elide: Text.ElideRight
            }

            ListView {
                id: mixerList
                objectName: "mixerList"
                width: parent.width
                height: root.streamsViewportHeight
                visible: root.streamsViewportHeight > 0
                y: root.showHeader ? root.headerHeight + root.headerGap : 0
                model: root.streams || []
                spacing: root.rowGap
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: root.maxVisibleRows > 0 && root.streamsContentHeight > height
                cacheBuffer: height * 2
                flickDeceleration: 4000
                maximumFlickVelocity: 200
                delegate: streamRowDelegate
            }
        }

        // Route picker sub-page: back bar + output sink list.
        Item {
            id: routePage
            width: mixerPageHost.width
            height: root.routePageHeight
            y: 0
            x: root.routeMode
                ? root.routeSlideSign * root.routeSlideDistance * (1 - root.routeSlideProgress)
                : -root.routeSlideSign * root.routeSlideDistance * root.routeSlideProgress
            opacity: root.routeMode ? root.routeSlideProgress : (1 - root.routeSlideProgress)
            visible: root.routeMode || root._routeSwapActive
            enabled: root.routeMode

            Item {
                id: mixerHeader
                objectName: "mixerHeader"
                width: parent.width
                height: root.routeHeaderHeight

                Rectangle {
                    anchors.fill: parent
                    radius: 4
                    color: headerHover.hovered
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                BarIcon {
                    id: mixerBackChevron
                    objectName: "mixerBackChevron"
                    x: 4
                    y: Math.round((mixerHeader.height - height) / 2)
                    width: 12
                    height: 12
                    source: "../lazerbar/icons/chevron-left.svg"
                    tint: headerHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted

                    Behavior on tint { ColorAnimation { duration: MotionTokens.fast } }
                }

                Text {
                    id: mixerHeaderTitle
                    objectName: "mixerHeaderTitle"
                    x: mixerBackChevron.x + mixerBackChevron.width + 6
                    y: Math.round((mixerHeader.height - height) / 2)
                    width: Math.max(0, Math.min(implicitWidth, mixerHeader.width - x - root.headerRuleReserve))
                    text: root.routeHeaderTitle()
                    color: headerHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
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

                HoverHandler { id: headerHover; enabled: root.routeMode }
                TapHandler {
                    objectName: "mixerHeaderTap"
                    enabled: root.routeMode
                    onTapped: mixerHeader.goBack()
                }
            }

            Text {
                width: parent.width
                height: root.sinksEmptyHeight
                visible: root.sinksEmptyHeight > 0
                y: root.routeHeaderHeight + root.headerGap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: Services.Tr.q("popup.audio.noOutputDevices")
                color: LazerTheme.textMuted
                font.pixelSize: 11
                elide: Text.ElideRight
            }

            ListView {
                id: mixerSinkList
                objectName: "mixerSinkList"
                width: parent.width
                height: root.sinksViewportHeight
                visible: root.sinksViewportHeight > 0
                y: root.routeHeaderHeight + root.headerGap
                model: root.sinks || []
                spacing: root.rowGap
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: root.maxVisibleRows > 0 && root.sinksContentHeight > height
                cacheBuffer: height * 2
                flickDeceleration: 4000
                maximumFlickVelocity: 200
                delegate: sinkPickerDelegate
            }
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

            objectName: "mixerRow" + streamRow.index
            width: mixerList.width
            height: root.streamRowHeight
            radius: 6
            color: streamRowHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

            HoverHandler { id: streamRowHover }

            // Per-application mute on the top-right.
            LazerSettingsActionButton {
                id: mixerMute
                objectName: "mixerMuteButton"
                x: streamRow.width - root.cardPadding - root.muteSize
                y: 6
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

            // Route selector chip sits beside mute on the identity line so the
            // entire second row belongs to the volume slider and readout.
            Rectangle {
                id: routeChip
                objectName: "mixerRouteChip"
                width: Math.min(root.routeChipMaxWidth, Math.max(48, routeChipLabel.implicitWidth + 22))
                height: 18
                x: mixerMute.x - 6 - width
                y: 7
                radius: 4
                enabled: streamRow.routeText !== ""
                opacity: enabled ? 1 : LazerTheme.settingsDisabledAlpha
                color: routeChipHover.hovered ? LazerTheme.settingsSelected : LazerTheme.settingsTrack

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

                BarIcon {
                    id: routeChipGlyph
                    objectName: "mixerRouteGlyph"
                    x: 5
                    y: Math.round((routeChip.height - height) / 2)
                    width: 9
                    height: 9
                    source: "../lazerbar/icons/chevron-right.svg"
                    tint: routeChipHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted

                    Behavior on tint { ColorAnimation { duration: MotionTokens.fast } }
                }

                Text {
                    id: routeChipLabel
                    objectName: "mixerRouteLabel"
                    x: routeChipGlyph.x + routeChipGlyph.width + 4
                    y: Math.round((routeChip.height - height) / 2)
                    width: Math.max(0, routeChip.width - x - 6)
                    text: streamRow.routeText === "" ? Services.Tr.q("popup.audio.reading") : streamRow.routeText
                    color: routeChipHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                    font.pixelSize: 10
                    elide: Text.ElideRight
                    maximumLineCount: 1

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                function openPicker() { root.openRoutePicker(streamRow.modelData) }

                HoverHandler { id: routeChipHover; enabled: routeChip.enabled }
                TapHandler {
                    objectName: "mixerRouteTap" + streamRow.index
                    enabled: routeChip.enabled
                    onTapped: routeChip.openPicker()
                }
            }

            // Identity: application name and optional media title bounded against the route chip.
            Text {
                id: mixerAppName
                objectName: "mixerAppName"
                x: root.textLeft
                y: 9
                height: 14
                width: Math.max(0, Math.min(implicitWidth, (routeChip.x - root.textLeft - 8) * root.nameColumnRatio))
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
                y: 9
                height: 14
                width: Math.max(0, routeChip.x - x - 8)
                visible: width > 12
                verticalAlignment: Text.AlignVCenter
                text: streamRow.mediaText
                color: LazerTheme.textMuted
                font.pixelSize: 11
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            // Full-width control line: slider on the left, monospace level on the right.
            Text {
                id: mixerPercent
                objectName: "mixerLevelText"
                x: streamRow.width - root.cardPadding - root.valueTextWidth
                y: 31
                width: root.valueTextWidth
                height: 14
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignRight
                text: streamRow.valid ? Math.round(streamRow.level * 100) + "%" : ""
                color: streamRow.muted ? LazerTheme.textMuted : LazerTheme.textPrimary
                font.family: Services.SettingsService.monoFontFamily
                font.pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            LazerSettingsSlider {
                id: mixerSlider
                objectName: "mixerSlider" + streamRow.index
                x: root.cardPadding
                y: 27
                width: Math.max(80, mixerPercent.x - root.cardPadding - 8)
                height: 22
                opacity: streamRow.muted ? MotionTokens.disabledOpacity : 1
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

                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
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
            width: mixerSinkList.width
            height: root.sinkRowHeight
            selected: pickerRow.valid
                && root.routeText(root.routeTarget || root._displayRouteTarget) === root.sinkLabel(pickerRow.modelData)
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
