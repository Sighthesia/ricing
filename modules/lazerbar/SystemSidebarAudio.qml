import QtQuick
import QtQuick.Effects
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services
import "../../services/volume/VolumeLogic.js" as VolumeLogic

// Right system sidebar audio page (pavucontrol parity): chromeless view under
// pinned panel header with 4 sliding tabs (Output / Input / Apps / Cards),
// 0-150% volume boost sliders, hardware port switching, playback + capture
// stream mixers with unified route picker drawer, and card profile switching.
Item {
    id: root

    property var volumeService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1

    property string activeTab: "output"
    property string _outgoingTab: ""
    property bool _tabSwapActive: false
    property real tabSlideProgress: 1
    property int tabSlideSign: 1
    readonly property real tabSlideDistance: Math.max(tabViewport.width, 320)

    // Unified route picker state: routeKind is "playback" (sinks) or "capture" (sources).
    property var routeTarget: null
    property var _displayRouteTarget: null
    property string routeKind: "playback"
    property string _displayRouteKind: "playback"
    property bool _routeSwapActive: false
    property real routeSlideProgress: 1
    property int routeSlideSign: 1
    readonly property bool routeMode: routeTarget !== null
    readonly property real routeSlideDistance: Math.max(appsPageHost.width, 320)

    property var _polledService: null

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property real boostCap: 1.5

    readonly property real sinkVolume: root.volumeService ? Number(root.volumeService.sinkVolume) || 0 : 0
    readonly property bool sinkMuted: root.volumeService ? root.volumeService.sinkMuted === true : false
    readonly property real sourceVolume: root.volumeService ? Number(root.volumeService.sourceVolume) || 0 : 0
    readonly property bool sourceMuted: root.volumeService ? root.volumeService.sourceMuted === true : false
    readonly property var sinks: root.volumeService && root.volumeService.sinks ? root.volumeService.sinks : []
    readonly property var sources: root.volumeService && root.volumeService.sources ? root.volumeService.sources : []
    readonly property var streams: root.volumeService && root.volumeService.streams ? root.volumeService.streams : []
    readonly property var captureStreams: root.volumeService && root.volumeService.captureStreams ? root.volumeService.captureStreams : []
    readonly property var cards: root.volumeService && root.volumeService.cards ? root.volumeService.cards : []

    readonly property var defaultSinkPorts: root.volumeService && root.volumeService.defaultSinkNode
        ? root.volumeService.portsForSink(root.volumeService.defaultSinkNode) : null
    readonly property var defaultSourcePorts: root.volumeService && root.volumeService.defaultSourceNode
        ? root.volumeService.portsForSource(root.volumeService.defaultSourceNode) : null
    readonly property bool hasMultipleSinkPorts: !!(defaultSinkPorts && defaultSinkPorts.ports && defaultSinkPorts.ports.length > 1)
    readonly property bool hasMultipleSourcePorts: !!(defaultSourcePorts && defaultSourcePorts.ports && defaultSourcePorts.ports.length > 1)

    readonly property int activeTabIndex: tabIndexOf(activeTab)
    readonly property var tabModel: [
        { key: "output", label: Services.Tr.q("popup.audio.output"), count: root.sinks.length },
        { key: "input", label: Services.Tr.q("popup.audio.input"), count: root.sources.length },
        { key: "apps", label: Services.Tr.q("popup.audio.applications"), count: root.streams.length + root.captureStreams.length },
        { key: "config", label: Services.Tr.q("sidebar.audio.config"), count: root.cards.length }
    ]

    function tabIndexOf(key) {
        if (key === "input") return 1
        if (key === "apps") return 2
        if (key === "config") return 3
        return 0
    }

    function tabVisible(key) {
        return root.activeTab === key || root._outgoingTab === key
    }

    function tabX(key) {
        if (!root._tabSwapActive)
            return 0
        if (root.activeTab === key)
            return root.tabSlideSign * root.tabSlideDistance * (1 - root.tabSlideProgress)
        if (root._outgoingTab === key)
            return -root.tabSlideSign * root.tabSlideDistance * root.tabSlideProgress
        return 0
    }

    function tabOpacity(key) {
        if (!root._tabSwapActive)
            return root.activeTab === key ? 1 : 0
        if (root.activeTab === key)
            return root.tabSlideProgress
        if (root._outgoingTab === key)
            return 1 - root.tabSlideProgress
        return 0
    }

    function switchTab(nextKey) {
        if (nextKey === root.activeTab && root._outgoingTab === "")
            return
        if (root.tabSlideProgress < 1) {
            tabSlideMotion.stop()
            root.tabSlideProgress = 1
        }
        root.tabSlideSign = root.tabIndexOf(nextKey) >= root.tabIndexOf(root.activeTab) ? 1 : -1
        if (MotionTokens.reducedMotion) {
            root._tabSwapActive = false
            root._outgoingTab = ""
            root.activeTab = nextKey
            root.tabSlideProgress = 1
            if (nextKey !== "apps")
                root.resetRoutePickerImmediate()
            return
        }
        root._tabSwapActive = true
        root.tabSlideProgress = 0
        root._outgoingTab = root.activeTab
        root.activeTab = nextKey
        tabSlideMotion.restart()
    }

    function openRoutePicker(stream, kind) {
        var resolvedKind = kind === "capture" ? "capture" : "playback"
        var label = resolvedKind === "capture"
            ? root.captureRouteLabel(stream)
            : root.streamRouteLabel(stream)
        if (!stream || label === "")
            return
        if (root.routeMode && root.routeTarget === stream && root.routeKind === resolvedKind && !root._routeSwapActive)
            return
        if (root.routeSlideProgress < 1) {
            routeSlideMotion.stop()
            root.routeSlideProgress = 1
        }
        root._displayRouteTarget = stream
        root._displayRouteKind = resolvedKind
        root.routeKind = resolvedKind
        root.routeSlideSign = 1
        routeScroll.contentY = 0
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
        if (root.routeTarget !== null) {
            root._displayRouteTarget = root.routeTarget
            root._displayRouteKind = root.routeKind
        }
        root.routeSlideSign = -1
        if (MotionTokens.reducedMotion) {
            root.resetRoutePickerImmediate()
            return
        }
        root._routeSwapActive = true
        root.routeSlideProgress = 0
        root.routeTarget = null
        routeSlideMotion.restart()
    }

    function resetRoutePickerImmediate() {
        routeSlideMotion.stop()
        root.routeTarget = null
        root._displayRouteTarget = null
        root._routeSwapActive = false
        root.routeSlideProgress = 1
    }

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
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
        root.resetRoutePickerImmediate()
        root.syncRoutePolling()
    }

    function endSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
        root.resetRoutePickerImmediate()
        root.stopRoutePolling()
    }

    function focusPrimary() {
        if (!root.interactive || !root.contentReady)
            return
        if (root.activeTab === "input")
            inputScroll.forceActiveFocus()
        else if (root.activeTab === "apps")
            (root.routeMode ? routeScroll : streamsScroll).forceActiveFocus()
        else if (root.activeTab === "config")
            configScroll.forceActiveFocus()
        else
            outputScroll.forceActiveFocus()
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
        return Math.round(Math.max(0, Math.min(root.boostCap, raw)) * 100) + "%"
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
            ? root.volumeService.streamLevel(stream, root.boostCap)
            : VolumeLogic.streamLevel(stream, root.boostCap)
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

    function captureRouteLabel(stream) {
        if (!root.volumeService || typeof root.volumeService.captureRouteLabel !== "function")
            return ""
        return root.volumeService.captureRouteLabel(stream)
    }

    function profileLabel(profile) {
        if (!profile)
            return ""
        if (profile.isOff || profile.name === "off")
            return Services.Tr.q("sidebar.audio.profileOff")
        return String(profile.description || profile.name || "")
    }

    onActivePageChanged: {
        if (!activePage)
            root.resetRoutePickerImmediate()
        root.syncRoutePolling()
    }
    onInteractiveChanged: root.syncRoutePolling()
    onVolumeServiceChanged: root.syncRoutePolling()
    Component.onDestruction: root.stopRoutePolling()

    // Single clock driving horizontal tab transitions.
    NumberAnimation {
        id: tabSlideMotion
        target: root
        property: "tabSlideProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
        easing.type: Easing.OutCubic
        onFinished: {
            if (root.tabSlideProgress >= 1) {
                root._outgoingTab = ""
                root._tabSwapActive = false
                if (root.activeTab !== "apps")
                    root.resetRoutePickerImmediate()
            }
        }
    }

    // Single clock driving the applications <-> route picker drill-down drawer.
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

    // Segmented Output / Input / Applications / Cards tab strip over pinned rail backing.
    Item {
        id: tabBand
        z: 2
        width: root.width
        height: 34
        opacity: Logic.staggerEase(root.waveProgress, 0)
        transform: Translate {
            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 14)
        }
        readonly property real tabWidth: width / root.tabModel.length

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
                        root.switchTab(audioTab.modelData.key)
                    }
                }
            }
        }

        Rectangle {
            y: tabBand.height - height
            x: root.activeTabIndex * tabBand.tabWidth + 10
            width: Math.max(16, tabBand.tabWidth - 20)
            height: LazerTheme.barIndicatorHeight
            radius: LazerTheme.barIndicatorRadius
            color: LazerTheme.accentColor
            Behavior on x {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
        }
    }

    // Clipped viewport over the pinned section backing.
    Item {
        id: tabViewport
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true

        // Output tab: master 0-150% volume, mute, device picker, and hardware port selector.
        Flickable {
            id: outputScroll
            x: root.tabX("output")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("output")
            opacity: root.tabOpacity("output")
            enabled: root.interactive && root.activeTab === "output"
            contentWidth: width
            contentHeight: outputColumn.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: outputColumn
                x: 12
                y: 12
                width: outputScroll.width - 24
                spacing: 6

                Item {
                    width: parent.width
                    height: outputVolRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }

                    LazerSettingsRow {
                        id: outputVolRow
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.outputVolume")
                        currentValue: Math.round(Math.max(0, Math.min(root.boostCap, root.sinkVolume)) * 100)

                        LazerSettingsSlider {
                            from: 0
                            to: 150
                            defaultValue: 100
                            stepSize: 1
                            suffix: "%"
                            value: Math.round(Math.max(0, Math.min(root.boostCap, root.sinkVolume)) * 100)
                            onValueModified: function(next) {
                                if (root.volumeService)
                                    root.volumeService.setSinkVolume(Math.max(0, Math.min(root.boostCap, Number(next) / 100)))
                            }
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: outputMuteRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }

                    LazerSettingsRow {
                        id: outputMuteRow
                        width: parent.width
                        labelText: Services.Tr.q("popup.audio.mute")
                        currentValue: root.sinkMuted

                        LazerSettingsToggle {
                            checked: root.sinkMuted
                            onToggled: if (root.volumeService) root.volumeService.toggleSinkMute()
                        }
                    }
                }

                Text {
                    width: parent.width
                    height: visible ? 28 : 0
                    visible: root.sinks.length === 0
                    opacity: Logic.staggerEase(root.waveProgress, 3)
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: Services.Tr.q("popup.audio.noOutputDevices")
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                Repeater {
                    model: root.sinks

                    delegate: Item {
                        id: sinkWrap
                        required property var modelData
                        required property int index
                        width: outputColumn.width
                        height: 40
                        opacity: Logic.staggerEase(root.waveProgress, 3 + sinkWrap.index)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3 + sinkWrap.index, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3 + sinkWrap.index, 28)
                        }

                        LazerSelectableRow {
                            id: sinkRow
                            anchors.fill: parent
                            selected: root.isDefaultSink(sinkWrap.modelData)
                            labelText: root.deviceLabel(sinkWrap.modelData)
                            stateText: root.deviceLevelLabel(sinkWrap.modelData)
                            stateFontFamily: root.monoFamily
                            stateColor: sinkRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: if (root.volumeService) root.volumeService.setAudioSink(sinkWrap.modelData)
                        }
                    }
                }

                // Hardware port switcher when the active output exposes multiple ports.
                Item {
                    id: sinkPortDrawer
                    width: parent.width
                    readonly property real targetHeight: root.hasMultipleSinkPorts ? sinkPortCol.implicitHeight + 6 : 0
                    height: targetHeight
                    visible: root.hasMultipleSinkPorts || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Column {
                        id: sinkPortCol
                        y: 6
                        width: parent.width
                        spacing: 6

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.audio.port")
                            color: LazerTheme.textMuted
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }

                        Repeater {
                            model: root.hasMultipleSinkPorts ? root.defaultSinkPorts.ports : []

                            delegate: LazerSelectableRow {
                                id: sinkPortRow
                                required property var modelData
                                width: sinkPortCol.width
                                height: 36
                                selected: root.defaultSinkPorts && root.defaultSinkPorts.activePort === sinkPortRow.modelData.name
                                labelText: String(sinkPortRow.modelData.description || sinkPortRow.modelData.name || "")
                                stateText: sinkPortRow.selected ? Services.Tr.q("popup.audio.current") : ""
                                stateColor: LazerTheme.settingsAccent
                                onActivated: {
                                    if (root.volumeService && root.volumeService.defaultSinkNode)
                                        root.volumeService.setSinkPort(root.volumeService.defaultSinkNode.name, sinkPortRow.modelData.name)
                                }
                            }
                        }
                    }
                }
            }
        }

        // Input tab: master 0-150% gain, mute, source picker, and hardware port selector.
        Flickable {
            id: inputScroll
            x: root.tabX("input")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("input")
            opacity: root.tabOpacity("input")
            enabled: root.interactive && root.activeTab === "input"
            contentWidth: width
            contentHeight: inputColumn.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: inputColumn
                x: 12
                y: 12
                width: inputScroll.width - 24
                spacing: 6

                Item {
                    width: parent.width
                    height: inputVolRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }

                    LazerSettingsRow {
                        id: inputVolRow
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.inputVolume")
                        currentValue: Math.round(Math.max(0, Math.min(root.boostCap, root.sourceVolume)) * 100)

                        LazerSettingsSlider {
                            from: 0
                            to: 150
                            defaultValue: 100
                            stepSize: 1
                            suffix: "%"
                            value: Math.round(Math.max(0, Math.min(root.boostCap, root.sourceVolume)) * 100)
                            onValueModified: function(next) {
                                if (root.volumeService)
                                    root.volumeService.setSourceVolume(Math.max(0, Math.min(root.boostCap, Number(next) / 100)))
                            }
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: inputMuteRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }

                    LazerSettingsRow {
                        id: inputMuteRow
                        width: parent.width
                        labelText: Services.Tr.q("sidebar.audio.inputMute")
                        currentValue: root.sourceMuted

                        LazerSettingsToggle {
                            checked: root.sourceMuted
                            onToggled: if (root.volumeService) root.volumeService.toggleSourceMute()
                        }
                    }
                }

                Text {
                    width: parent.width
                    height: visible ? 28 : 0
                    visible: root.sources.length === 0
                    opacity: Logic.staggerEase(root.waveProgress, 3)
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: Services.Tr.q("popup.audio.noInputDevices")
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                Repeater {
                    model: root.sources

                    delegate: Item {
                        id: sourceWrap
                        required property var modelData
                        required property int index
                        width: inputColumn.width
                        height: 40
                        opacity: Logic.staggerEase(root.waveProgress, 3 + sourceWrap.index)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3 + sourceWrap.index, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3 + sourceWrap.index, 28)
                        }

                        LazerSelectableRow {
                            id: sourceRow
                            anchors.fill: parent
                            selected: root.isDefaultSource(sourceWrap.modelData)
                            labelText: root.deviceLabel(sourceWrap.modelData)
                            stateText: root.deviceLevelLabel(sourceWrap.modelData)
                            stateFontFamily: root.monoFamily
                            stateColor: sourceRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: if (root.volumeService) root.volumeService.setAudioSource(sourceWrap.modelData)
                        }
                    }
                }

                // Hardware port switcher when the active input exposes multiple ports.
                Item {
                    id: sourcePortDrawer
                    width: parent.width
                    readonly property real targetHeight: root.hasMultipleSourcePorts ? sourcePortCol.implicitHeight + 6 : 0
                    height: targetHeight
                    visible: root.hasMultipleSourcePorts || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Column {
                        id: sourcePortCol
                        y: 6
                        width: parent.width
                        spacing: 6

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.audio.port")
                            color: LazerTheme.textMuted
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }

                        Repeater {
                            model: root.hasMultipleSourcePorts ? root.defaultSourcePorts.ports : []

                            delegate: LazerSelectableRow {
                                id: sourcePortRow
                                required property var modelData
                                width: sourcePortCol.width
                                height: 36
                                selected: root.defaultSourcePorts && root.defaultSourcePorts.activePort === sourcePortRow.modelData.name
                                labelText: String(sourcePortRow.modelData.description || sourcePortRow.modelData.name || "")
                                stateText: sourcePortRow.selected ? Services.Tr.q("popup.audio.current") : ""
                                stateColor: LazerTheme.settingsAccent
                                onActivated: {
                                    if (root.volumeService && root.volumeService.defaultSourceNode)
                                        root.volumeService.setSourcePort(root.volumeService.defaultSourceNode.name, sourcePortRow.modelData.name)
                                }
                            }
                        }
                    }
                }
            }
        }

        // Applications tab: Playback + Recording mixers and unified route picker drawer.
        Item {
            id: appsPageHost
            x: root.tabX("apps")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("apps")
            opacity: root.tabOpacity("apps")
            enabled: root.interactive && root.activeTab === "apps"
            clip: true

            Flickable {
                id: streamsScroll
                x: !root._routeSwapActive ? 0
                    : (!root.routeMode
                        ? root.routeSlideSign * root.routeSlideDistance * (1 - root.routeSlideProgress)
                        : -root.routeSlideSign * root.routeSlideDistance * root.routeSlideProgress)
                y: 0
                width: appsPageHost.width
                height: appsPageHost.height
                visible: !root.routeMode || root._routeSwapActive
                opacity: !root._routeSwapActive ? (!root.routeMode ? 1 : 0)
                    : (!root.routeMode ? root.routeSlideProgress : 1 - root.routeSlideProgress)
                enabled: appsPageHost.enabled && !root.routeMode
                contentWidth: width
                contentHeight: streamsColumn.implicitHeight + 24
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: enabled && contentHeight > height

                Column {
                    id: streamsColumn
                    x: 12
                    y: 12
                    width: streamsScroll.width - 24
                    spacing: 6

                    // Playback section header.
                    Text {
                        width: parent.width
                        text: Services.Tr.q("sidebar.audio.playback")
                        color: LazerTheme.textMuted
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        opacity: Logic.staggerEase(root.waveProgress, 1)
                    }

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: root.streams.length === 0
                        opacity: Logic.staggerEase(root.waveProgress, 1)
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.audio.nothingPlaying")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.streams

                        delegate: Rectangle {
                            id: streamCard
                            required property var modelData
                            required property int index
                            readonly property real level: root.streamLevel(streamCard.modelData)
                            readonly property bool muted: root.streamMuted(streamCard.modelData)
                            readonly property string routeText: root.streamRouteLabel(streamCard.modelData)
                            readonly property string mediaText: root.streamMediaName(streamCard.modelData)

                            width: streamsColumn.width
                            height: 58
                            radius: 6
                            opacity: Logic.staggerEase(root.waveProgress, 1 + streamCard.index)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1 + streamCard.index, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1 + streamCard.index, 28)
                            }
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

                                ClickFlash {
                                    id: routeChipFlash
                                    anchors.fill: parent
                                    radius: 4
                                    surfaceColor: LazerTheme.settingsCard
                                }

                                HoverHandler { id: routeChipHover; enabled: appRouteChip.enabled }
                                TapHandler {
                                    enabled: appRouteChip.enabled
                                    onTapped: {
                                        routeChipFlash.restart()
                                        root.openRoutePicker(streamCard.modelData, "playback")
                                    }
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
                                x: streamCard.width - 10 - 38
                                y: 34
                                width: 38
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
                                to: 150
                                defaultValue: 100
                                stepSize: 1
                                suffix: "%"
                                value: Math.round(streamCard.level * 100)
                                onValueModified: function(next) {
                                    if (root.volumeService)
                                        root.volumeService.setStreamVolume(streamCard.modelData, Math.max(0, Math.min(root.boostCap, Number(next) / 100)))
                                }
                                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }

                    // Recording (capture) section divider and header.
                    Item { width: parent.width; height: 4 }

                    Text {
                        width: parent.width
                        text: Services.Tr.q("sidebar.audio.recording")
                        color: LazerTheme.textMuted
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        opacity: Logic.staggerEase(root.waveProgress, 2 + Math.min(3, root.streams.length))
                    }

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: root.captureStreams.length === 0
                        opacity: Logic.staggerEase(root.waveProgress, 2 + Math.min(3, root.streams.length))
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("sidebar.audio.nothingRecording")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.captureStreams

                        delegate: Rectangle {
                            id: captureCard
                            required property var modelData
                            required property int index
                            readonly property real level: root.streamLevel(captureCard.modelData)
                            readonly property bool muted: root.streamMuted(captureCard.modelData)
                            readonly property string routeText: root.captureRouteLabel(captureCard.modelData)
                            readonly property string mediaText: root.streamMediaName(captureCard.modelData)
                            readonly property int waveSlot: 2 + Math.min(3, root.streams.length) + captureCard.index

                            width: streamsColumn.width
                            height: 58
                            radius: 6
                            opacity: Logic.staggerEase(root.waveProgress, captureCard.waveSlot)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, captureCard.waveSlot, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, captureCard.waveSlot, 28)
                            }
                            color: captureHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                            HoverHandler { id: captureHover }

                            LazerSettingsActionButton {
                                id: capMuteBtn
                                x: captureCard.width - 10 - 22
                                y: 6
                                width: 22
                                height: 22
                                iconSource: Qt.resolvedUrl("../bar/icons/" + (captureCard.muted ? "volume-muted.svg" : "volume.svg"))
                                iconSize: 14
                                iconColor: captureCard.muted ? LazerTheme.settingsAccent : LazerTheme.textMuted
                                accessibleName: captureCard.muted ? Services.Tr.q("cc.media.unmute") : Services.Tr.q("cc.media.mute")
                                onActivated: if (root.volumeService) root.volumeService.toggleStreamMute(captureCard.modelData)
                            }

                            Rectangle {
                                id: capRouteChip
                                width: Math.min(126, Math.max(52, capRouteLabel.implicitWidth + 16))
                                height: 20
                                x: capMuteBtn.x - 6 - width
                                y: 7
                                radius: 4
                                enabled: captureCard.routeText !== ""
                                opacity: enabled ? 1 : LazerTheme.settingsDisabledAlpha
                                color: capRouteHover.hovered ? LazerTheme.settingsSelected : LazerTheme.settingsTrack
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                Behavior on opacity { ColorAnimation { duration: MotionTokens.fast } }

                                Text {
                                    id: capRouteLabel
                                    anchors.centerIn: parent
                                    width: Math.min(implicitWidth, capRouteChip.width - 12)
                                    text: captureCard.routeText === "" ? Services.Tr.q("popup.audio.reading") : captureCard.routeText
                                    color: capRouteHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                ClickFlash {
                                    id: capRouteFlash
                                    anchors.fill: parent
                                    radius: 4
                                    surfaceColor: LazerTheme.settingsCard
                                }

                                HoverHandler { id: capRouteHover; enabled: capRouteChip.enabled }
                                TapHandler {
                                    enabled: capRouteChip.enabled
                                    onTapped: {
                                        capRouteFlash.restart()
                                        root.openRoutePicker(captureCard.modelData, "capture")
                                    }
                                }
                            }

                            Text {
                                id: capNameText
                                x: 10
                                y: 9
                                width: Math.max(0, Math.min(implicitWidth, (capRouteChip.x - 18) * 0.65))
                                text: root.streamAppName(captureCard.modelData)
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                                font.bold: true
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }

                            Text {
                                x: capNameText.x + capNameText.width + 6
                                y: 10
                                width: Math.max(0, capRouteChip.x - x - 8)
                                visible: width > 12 && captureCard.mediaText !== ""
                                text: captureCard.mediaText
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }

                            Text {
                                id: capPctText
                                x: captureCard.width - 10 - 38
                                y: 34
                                width: 38
                                horizontalAlignment: Text.AlignRight
                                text: Math.round(captureCard.level * 100) + "%"
                                color: captureCard.muted ? LazerTheme.textMuted : LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            LazerSettingsSlider {
                                x: 10
                                y: 30
                                width: Math.max(80, capPctText.x - 18)
                                height: 22
                                opacity: captureCard.muted ? MotionTokens.disabledOpacity : 1
                                from: 0
                                to: 150
                                defaultValue: 100
                                stepSize: 1
                                suffix: "%"
                                value: Math.round(captureCard.level * 100)
                                onValueModified: function(next) {
                                    if (root.volumeService)
                                        root.volumeService.setStreamVolume(captureCard.modelData, Math.max(0, Math.min(root.boostCap, Number(next) / 100)))
                                }
                                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }
                }
            }

            // Unified route picker drawer: sinks for playback, sources for capture.
            Flickable {
                id: routeScroll
                x: !root._routeSwapActive ? 0
                    : (root.routeMode
                        ? root.routeSlideSign * root.routeSlideDistance * (1 - root.routeSlideProgress)
                        : -root.routeSlideSign * root.routeSlideDistance * root.routeSlideProgress)
                y: 0
                width: appsPageHost.width
                height: appsPageHost.height
                visible: root.routeMode || root._routeSwapActive
                opacity: !root._routeSwapActive ? (root.routeMode ? 1 : 0)
                    : (root.routeMode ? root.routeSlideProgress : 1 - root.routeSlideProgress)
                enabled: appsPageHost.enabled && root.routeMode
                contentWidth: width
                contentHeight: routeColumn.implicitHeight + 24
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: enabled && contentHeight > height

                readonly property string effectiveKind: root.routeMode ? root.routeKind : root._displayRouteKind
                readonly property var activeTarget: root.routeTarget || root._displayRouteTarget

                Column {
                    id: routeColumn
                    x: 12
                    y: 12
                    width: routeScroll.width - 24
                    spacing: 6

                    Item {
                        id: routeBackRow
                        width: parent.width
                        height: 30

                        Rectangle {
                            anchors.fill: parent
                            radius: 4
                            color: routeBackHover.hovered
                                ? LazerTheme.settingsRowHover
                                : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        Item {
                            id: backChevronWrap
                            x: 8
                            anchors.verticalCenter: parent.verticalCenter
                            width: 12
                            height: 12

                            Image {
                                id: backChevronImg
                                anchors.fill: parent
                                source: "icons/chevron-left.svg"
                                fillMode: Image.PreserveAspectFit
                                visible: false
                            }

                            MultiEffect {
                                anchors.fill: backChevronImg
                                source: backChevronImg
                                colorization: 1
                                colorizationColor: routeBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }

                        Text {
                            x: 26
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 34
                            text: routeScroll.activeTarget
                                ? Services.Tr.q(routeScroll.effectiveKind === "capture"
                                    ? "sidebar.audio.inputFor" : "popup.audio.outputFor",
                                    { name: root.streamAppName(routeScroll.activeTarget) })
                                : ""
                            color: routeBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        ClickFlash {
                            id: routeBackFlash
                            anchors.fill: parent
                            radius: 4
                            surfaceColor: LazerTheme.settingsSection
                        }

                        HoverHandler { id: routeBackHover; enabled: routeScroll.enabled }
                        TapHandler {
                            enabled: routeScroll.enabled
                            onTapped: {
                                routeBackFlash.restart()
                                root.closeRoutePicker()
                            }
                        }
                    }

                    Repeater {
                        model: routeScroll.effectiveKind === "capture" ? root.sources : root.sinks

                        delegate: LazerSelectableRow {
                            id: routeDeviceRow
                            required property var modelData
                            readonly property bool isCapture: routeScroll.effectiveKind === "capture"
                            width: routeColumn.width
                            height: 40
                            selected: routeScroll.activeTarget !== null
                                && (isCapture
                                    ? root.captureRouteLabel(routeScroll.activeTarget) === root.deviceLabel(routeDeviceRow.modelData)
                                    : root.streamRouteLabel(routeScroll.activeTarget) === root.deviceLabel(routeDeviceRow.modelData))
                            labelText: root.deviceLabel(routeDeviceRow.modelData)
                            stateText: routeDeviceRow.selected
                                ? Services.Tr.q("popup.audio.current")
                                : ((isCapture ? root.isDefaultSource(routeDeviceRow.modelData) : root.isDefaultSink(routeDeviceRow.modelData))
                                    ? Services.Tr.q("popup.audio.systemDefault") : "")
                            stateColor: routeDeviceRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                            onActivated: {
                                if (root.volumeService && root.routeTarget) {
                                    if (routeDeviceRow.isCapture)
                                        root.volumeService.moveCaptureStreamToSource(root.routeTarget, routeDeviceRow.modelData)
                                    else
                                        root.volumeService.moveStreamToSink(root.routeTarget, routeDeviceRow.modelData)
                                }
                                root.closeRoutePicker()
                            }
                        }
                    }
                }
            }
        }

        // Configuration tab: sound cards and available profile switchers.
        Flickable {
            id: configScroll
            x: root.tabX("config")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("config")
            opacity: root.tabOpacity("config")
            enabled: root.interactive && root.activeTab === "config"
            contentWidth: width
            contentHeight: configColumn.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: configColumn
                x: 12
                y: 12
                width: configScroll.width - 24
                spacing: 8

                Text {
                    width: parent.width
                    height: visible ? 32 : 0
                    visible: root.cards.length === 0
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: Services.Tr.q("sidebar.audio.noCards")
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                Repeater {
                    model: root.cards

                    delegate: Rectangle {
                        id: cardBox
                        required property var modelData
                        required property int index
                        width: configColumn.width
                        height: cardCol.implicitHeight + 16
                        radius: 6
                        color: LazerTheme.settingsCard
                        opacity: Logic.staggerEase(root.waveProgress, 1 + cardBox.index)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1 + cardBox.index, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1 + cardBox.index, 28)
                        }
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                        Column {
                            id: cardCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 8
                            spacing: 6

                            Item {
                                width: parent.width
                                height: 18

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 4
                                    anchors.right: parent.right
                                    anchors.rightMargin: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(cardBox.modelData.description || cardBox.modelData.name || "")
                                    color: LazerTheme.textPrimary
                                    font.pixelSize: 12
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                            }

                            Repeater {
                                model: cardBox.modelData.profiles || []

                                delegate: LazerSelectableRow {
                                    id: profileRow
                                    required property var modelData
                                    width: cardCol.width
                                    height: 36
                                    selected: cardBox.modelData.activeProfile === profileRow.modelData.name
                                    labelText: root.profileLabel(profileRow.modelData)
                                    stateText: profileRow.selected ? Services.Tr.q("popup.audio.current") : ""
                                    stateColor: LazerTheme.settingsAccent
                                    onActivated: {
                                        if (root.volumeService)
                                            root.volumeService.setCardProfile(cardBox.modelData.name, profileRow.modelData.name)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
