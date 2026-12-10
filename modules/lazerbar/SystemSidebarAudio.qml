import QtQuick
import "../../services" as Services
import "../../services/volume/VolumeLogic.js" as VolumeLogic

// Right system sidebar audio page: master output/input controls, device pickers,
// and per-application playback mixer with inline output routing.
Item {
    id: root

    property var volumeService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false

    property string activeTab: "output"
    property var routeTarget: null
    property var _polledService: null

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale

    readonly property real sinkVolume: root.volumeService ? Number(root.volumeService.sinkVolume) || 0 : 0
    readonly property bool sinkMuted: root.volumeService ? root.volumeService.sinkMuted === true : false
    readonly property real sourceVolume: root.volumeService ? Number(root.volumeService.sourceVolume) || 0 : 0
    readonly property bool sourceMuted: root.volumeService ? root.volumeService.sourceMuted === true : false
    readonly property var sinks: root.volumeService && root.volumeService.sinks ? root.volumeService.sinks : []
    readonly property var sources: root.volumeService && root.volumeService.sources ? root.volumeService.sources : []
    readonly property var streams: root.volumeService && root.volumeService.streams ? root.volumeService.streams : []
    readonly property int activeTabIndex: activeTab === "input" ? 1 : (activeTab === "apps" ? 2 : 0)
    readonly property var tabModel: [
        { key: "output", label: Services.Tr.q("popup.audio.output"), count: root.sinks.length },
        { key: "input", label: Services.Tr.q("popup.audio.input"), count: root.sources.length },
        { key: "apps", label: Services.Tr.q("popup.audio.applications"), count: root.streams.length }
    ]

    function syncRoutePolling() {
        var shouldPoll = root.activePage && root.interactive && !!root.volumeService
        if (shouldPoll) {
            if (root._polledService !== root.volumeService) {
                root.stopRoutePolling()
                if (typeof root.volumeService.setRoutePolling === "function") {
                    root.volumeService.setRoutePolling(true)
                    root._polledService = root.volumeService
                }
            }
            return
        }
        root.stopRoutePolling()
    }

    function stopRoutePolling() {
        if (root._polledService && typeof root._polledService.setRoutePolling === "function")
            root._polledService.setRoutePolling(false)
        root._polledService = null
    }

    function beginSession() {
        root.routeTarget = null
        root.syncRoutePolling()
    }

    function endSession() {
        root.routeTarget = null
        root.stopRoutePolling()
    }

    function focusPrimary() {
        if (root.interactive && root.contentReady)
            scrollView.forceActiveFocus()
    }

    function deviceLabel(node) {
        if (!node)
            return ""
        if (root.volumeService && typeof root.volumeService.deviceLabel === "function")
            return root.volumeService.deviceLabel(node)
        var desc = node.description == null ? "" : String(node.description).trim()
        return desc !== "" ? desc : String(node.name || "")
    }

    function deviceLevelLabel(node) {
        if (!node || !node.audio)
            return ""
        if (node.audio.muted === true)
            return Services.Tr.q("popup.audio.muted")
        var raw = Number(node.audio.volume)
        if (!isFinite(raw))
            return ""
        return Math.round(Math.max(0, Math.min(1, raw)) * 100) + "%"
    }

    function isDefaultSink(node) {
        return !!(root.volumeService && typeof root.volumeService.isDefaultSink === "function"
            && root.volumeService.isDefaultSink(node))
    }

    function isDefaultSource(node) {
        return !!(root.volumeService && typeof root.volumeService.isDefaultSource === "function"
            && root.volumeService.isDefaultSource(node))
    }

    function streamAppName(stream) {
        return root.volumeService && typeof root.volumeService.streamAppName === "function"
            ? root.volumeService.streamAppName(stream) : VolumeLogic.streamAppName(stream)
    }

    function streamMediaName(stream) {
        return root.volumeService && typeof root.volumeService.streamMediaName === "function"
            ? root.volumeService.streamMediaName(stream) : VolumeLogic.streamMediaName(stream)
    }

    function streamLevel(stream) {
        return root.volumeService && typeof root.volumeService.streamLevel === "function"
            ? root.volumeService.streamLevel(stream) : VolumeLogic.streamLevel(stream)
    }

    function streamMuted(stream) {
        return root.volumeService && typeof root.volumeService.streamMuted === "function"
            ? root.volumeService.streamMuted(stream) : VolumeLogic.streamMuted(stream)
    }

    function streamRouteLabel(stream) {
        if (!root.volumeService || typeof root.volumeService.streamRouteLabel !== "function")
            return ""
        return root.volumeService.streamRouteLabel(stream)
    }

    onActivePageChanged: {
        if (!activePage)
            root.routeTarget = null
        root.syncRoutePolling()
    }
    onInteractiveChanged: root.syncRoutePolling()
    onVolumeServiceChanged: root.syncRoutePolling()
    Component.onDestruction: root.stopRoutePolling()

    // Full-height panel backing matching the settings surface.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsPanel
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Square-edged title band with live output percentage.
    Rectangle {
        id: titleBand
        z: 2
        width: root.width
        height: 52
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: statusReadout.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: Services.Tr.q("sidebar.audio")
            color: LazerTheme.textPrimary
            font.pixelSize: 16
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Text {
            id: statusReadout
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: root.sinkMuted ? Services.Tr.q("popup.audio.muted")
                : Math.round(Math.max(0, Math.min(1, root.sinkVolume)) * 100) + "%"
            color: root.sinkMuted ? LazerTheme.settingsAccent : LazerTheme.textMuted
            font.family: root.monoFamily
            font.pixelSize: Math.round(12 * root.monoScale)
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

    // Segmented Output / Input / Applications tab strip.
    Rectangle {
        id: tabBand
        z: 2
        anchors.top: titleBand.bottom
        width: root.width
        height: 34
        color: LazerTheme.settingsRail
        readonly property real tabWidth: width / 3
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: LazerTheme.divider
            opacity: 0.7
        }

        Repeater {
            model: root.tabModel

            delegate: Item {
                id: audioTab
                required property int index
                required property var modelData
                readonly property bool selected: root.activeTab === audioTab.modelData.key
                x: audioTab.index * tabBand.tabWidth
                width: tabBand.tabWidth
                height: tabBand.height

                Rectangle {
                    anchors.fill: parent
                    radius: 0
                    color: tabHover.hovered && !audioTab.selected
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                Row {
                    anchors.centerIn: parent
                    spacing: 4

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: audioTab.modelData.label
                        color: audioTab.selected || tabHover.hovered
                            ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 11
                        font.bold: audioTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: audioTab.modelData.count > 0
                        text: String(audioTab.modelData.count)
                        color: audioTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                        font.family: root.monoFamily
                        font.pixelSize: Math.round(10 * root.monoScale)
                        font.bold: audioTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }
                }

                ClickFlash {
                    id: tabFlash
                    anchors.fill: parent
                    radius: 0
                    surfaceColor: LazerTheme.settingsRail
                }

                HoverHandler { id: tabHover; enabled: root.interactive }
                TapHandler {
                    enabled: root.interactive
                    onTapped: {
                        tabFlash.restart()
                        root.activeTab = audioTab.modelData.key
                        root.routeTarget = null
                        scrollView.contentY = 0
                    }
                }
            }
        }

        Rectangle {
            y: tabBand.height - height
            x: root.activeTabIndex * tabBand.tabWidth + 12
            width: Math.max(16, tabBand.tabWidth - 24)
            height: LazerTheme.barIndicatorHeight
            radius: LazerTheme.barIndicatorRadius
            color: LazerTheme.accentColor
            Behavior on x {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
        }
    }

    // Main scrollable section surface.
    Rectangle {
        id: section
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        color: LazerTheme.settingsSection
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Flickable {
            id: scrollView
            anchors.fill: parent
            anchors.margins: 12
            contentWidth: width
            contentHeight: activeColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: root.interactive && contentHeight > height

            Column {
                id: activeColumn
                width: scrollView.width
                spacing: 10

                // Output master controls and hardware sink list.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.activeTab === "output"

                    LazerSettingsRow {
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.outputVolume")
                        currentValue: Math.round(Math.max(0, Math.min(1, root.sinkVolume)) * 100)

                        LazerSettingsSlider {
                            from: 0
                            to: 100
                            stepSize: 1
                            suffix: "%"
                            value: Math.round(Math.max(0, Math.min(1, root.sinkVolume)) * 100)
                            onValueModified: function(next) {
                                if (root.volumeService)
                                    root.volumeService.setSinkVolume(Math.max(0, Math.min(1, Number(next) / 100)))
                            }
                        }
                    }

                    LazerSettingsRow {
                        width: parent.width
                        labelText: Services.Tr.q("popup.audio.mute")
                        currentValue: root.sinkMuted

                        LazerSettingsToggle {
                            checked: root.sinkMuted
                            onToggled: if (root.volumeService) root.volumeService.toggleSinkMute()
                        }
                    }

                    Text {
                        width: parent.width
                        height: visible ? 28 : 0
                        visible: root.sinks.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.audio.noOutputDevices")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.sinks

                        delegate: LazerSelectableRow {
                            id: sinkRow
                            required property var modelData
                            width: activeColumn.width
                            height: 40
                            selected: root.isDefaultSink(sinkRow.modelData)
                            labelText: root.deviceLabel(sinkRow.modelData)
                            stateText: root.deviceLevelLabel(sinkRow.modelData)
                            stateFontFamily: root.monoFamily
                            stateColor: sinkRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: if (root.volumeService) root.volumeService.setAudioSink(sinkRow.modelData)
                        }
                    }
                }

                // Input master controls and hardware source list.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.activeTab === "input"

                    LazerSettingsRow {
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.inputVolume")
                        currentValue: Math.round(Math.max(0, Math.min(1, root.sourceVolume)) * 100)

                        LazerSettingsSlider {
                            from: 0
                            to: 100
                            stepSize: 1
                            suffix: "%"
                            value: Math.round(Math.max(0, Math.min(1, root.sourceVolume)) * 100)
                            onValueModified: function(next) {
                                if (root.volumeService)
                                    root.volumeService.setSourceVolume(Math.max(0, Math.min(1, Number(next) / 100)))
                            }
                        }
                    }

                    LazerSettingsRow {
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.inputMute")
                        currentValue: root.sourceMuted

                        LazerSettingsToggle {
                            checked: root.sourceMuted
                            onToggled: if (root.volumeService) root.volumeService.toggleSourceMute()
                        }
                    }

                    Text {
                        width: parent.width
                        height: visible ? 28 : 0
                        visible: root.sources.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.audio.noInputDevices")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.sources

                        delegate: LazerSelectableRow {
                            id: sourceRow
                            required property var modelData
                            width: activeColumn.width
                            height: 40
                            selected: root.isDefaultSource(sourceRow.modelData)
                            labelText: root.deviceLabel(sourceRow.modelData)
                            stateText: root.deviceLevelLabel(sourceRow.modelData)
                            stateFontFamily: root.monoFamily
                            stateColor: sourceRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: if (root.volumeService) root.volumeService.setAudioSource(sourceRow.modelData)
                        }
                    }
                }

                // Per-application playback mixer and inline route picker.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.activeTab === "apps"

                    // Inline route picker header + sink rows when choosing an app's output.
                    Item {
                        width: parent.width
                        height: 28
                        visible: root.routeTarget !== null

                        Rectangle {
                            anchors.fill: parent
                            radius: 4
                            color: routeBackHover.hovered
                                ? LazerTheme.settingsRowHover
                                : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        Image {
                            id: backChevron
                            x: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: 12
                            height: 12
                            source: "icons/chevron-left.svg"
                            opacity: routeBackHover.hovered ? 1 : 0.7
                        }

                        Text {
                            x: 24
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 32
                            text: root.routeTarget
                                ? Services.Tr.q("popup.audio.outputFor", { name: root.streamAppName(root.routeTarget) })
                                : ""
                            color: routeBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        HoverHandler { id: routeBackHover; enabled: root.routeTarget !== null }
                        TapHandler {
                            enabled: root.routeTarget !== null
                            onTapped: root.routeTarget = null
                        }
                    }

                    Repeater {
                        model: root.routeTarget !== null ? root.sinks : []

                        delegate: LazerSelectableRow {
                            id: routeSinkRow
                            required property var modelData
                            width: activeColumn.width
                            height: 40
                            selected: root.routeTarget !== null
                                && root.streamRouteLabel(root.routeTarget) === root.deviceLabel(routeSinkRow.modelData)
                            labelText: root.deviceLabel(routeSinkRow.modelData)
                            stateText: routeSinkRow.selected
                                ? Services.Tr.q("popup.audio.current")
                                : (root.isDefaultSink(routeSinkRow.modelData) ? Services.Tr.q("popup.audio.systemDefault") : "")
                            stateColor: routeSinkRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: {
                                if (root.volumeService && root.routeTarget)
                                    root.volumeService.moveStreamToSink(root.routeTarget, routeSinkRow.modelData)
                                root.routeTarget = null
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        height: visible ? 36 : 0
                        visible: root.routeTarget === null && root.streams.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.audio.nothingPlaying")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.routeTarget === null ? root.streams : []

                        delegate: Rectangle {
                            id: streamCard
                            required property var modelData
                            readonly property real level: root.streamLevel(streamCard.modelData)
                            readonly property bool muted: root.streamMuted(streamCard.modelData)
                            readonly property string routeText: root.streamRouteLabel(streamCard.modelData)
                            readonly property string mediaText: root.streamMediaName(streamCard.modelData)

                            width: activeColumn.width
                            height: 58
                            radius: 6
                            color: streamHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                            HoverHandler { id: streamHover }

                            LazerSettingsActionButton {
                                id: appMuteBtn
                                x: streamCard.width - 10 - 22
                                y: 6
                                width: 22
                                height: 22
                                iconSource: Qt.resolvedUrl("../bar/icons/" + (streamCard.muted ? "volume-muted.svg" : "volume.svg"))
                                iconSize: 14
                                iconColor: streamCard.muted ? LazerTheme.settingsAccent : LazerTheme.textMuted
                                accessibleName: streamCard.muted ? Services.Tr.q("cc.media.unmute") : Services.Tr.q("cc.media.mute")
                                onActivated: if (root.volumeService) root.volumeService.toggleStreamMute(streamCard.modelData)
                            }

                            Rectangle {
                                id: appRouteChip
                                width: Math.min(126, Math.max(52, appRouteLabel.implicitWidth + 16))
                                height: 20
                                x: appMuteBtn.x - 6 - width
                                y: 7
                                radius: 4
                                enabled: streamCard.routeText !== ""
                                opacity: enabled ? 1 : LazerTheme.settingsDisabledAlpha
                                color: routeChipHover.hovered ? LazerTheme.settingsSelected : LazerTheme.settingsTrack
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

                                Text {
                                    id: appRouteLabel
                                    anchors.centerIn: parent
                                    width: Math.min(implicitWidth, appRouteChip.width - 12)
                                    text: streamCard.routeText === "" ? Services.Tr.q("popup.audio.reading") : streamCard.routeText
                                    color: routeChipHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                HoverHandler { id: routeChipHover; enabled: appRouteChip.enabled }
                                TapHandler {
                                    enabled: appRouteChip.enabled
                                    onTapped: root.routeTarget = streamCard.modelData
                                }
                            }

                            Text {
                                id: appNameText
                                x: 10
                                y: 9
                                width: Math.max(0, Math.min(implicitWidth, (appRouteChip.x - 18) * 0.65))
                                text: root.streamAppName(streamCard.modelData)
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                                font.bold: true
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }

                            Text {
                                x: appNameText.x + appNameText.width + 6
                                y: 10
                                width: Math.max(0, appRouteChip.x - x - 8)
                                visible: width > 12 && streamCard.mediaText !== ""
                                text: streamCard.mediaText
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }

                            Text {
                                id: appPctText
                                x: streamCard.width - 10 - 36
                                y: 34
                                width: 36
                                horizontalAlignment: Text.AlignRight
                                text: Math.round(streamCard.level * 100) + "%"
                                color: streamCard.muted ? LazerTheme.textMuted : LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            LazerSettingsSlider {
                                x: 10
                                y: 30
                                width: Math.max(80, appPctText.x - 18)
                                height: 22
                                opacity: streamCard.muted ? MotionTokens.disabledOpacity : 1
                                from: 0
                                to: 100
                                stepSize: 1
                                suffix: "%"
                                value: Math.round(streamCard.level * 100)
                                onValueModified: function(next) {
                                    if (root.volumeService)
                                        root.volumeService.setStreamVolume(streamCard.modelData, Math.max(0, Math.min(1, Number(next) / 100)))
                                }
                                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }
                }
            }
        }
    }
}
