pragma ComponentBehavior: Bound
import QtQuick

// Own the notification center's reveal, keyboard focus and toast suppression.
Item {
    id: root

    property var notificationService: null
    property var volumeService: null
    property var networkService: null
    property var bluetoothService: null
    property var batteryService: null
    property var calendarService: null
    property var uiSettings: null
    property var saveCallback: null
    property string activePage: "notifications"
    property string phase: "closed"
    readonly property bool interactive: root.phase === "opening" || root.phase === "open"
    readonly property bool blocksDesktop: root.phase !== "closed"
    // The owner window follows this: the card column plus whichever rail is
    // showing. A fixed panel width would leave a gutter between them.
    readonly property real requiredWidth: root.panel
        ? root.panel.contentWidth + root.panel.sidebarWidth
        : LazerTheme.settingsContentWidth + (root.uiSettings
            && root.uiSettings.notificationCenterSidebarExpanded === false
            ? LazerTheme.settingsSidebarContractedWidth
            : LazerTheme.settingsSidebarExpandedWidth)
    property real progress: 0
    property Item opener: null
    property bool _restoreFocus: false
    property bool _panelArmed: false
    property bool _openPending: false
    property var _heldPopupService: null
    readonly property NotificationCenterPanel panel: panelLoader.item as NotificationCenterPanel

    signal closed()

    visible: root.blocksDesktop
    enabled: root.blocksDesktop
    // The flung card leaves the panel into the owner's left reserve; the
    // owner window clips the surface, not the overlay.
    clip: false
    Keys.onEscapePressed: event => { root.closeAndRestoreFocus(); event.accepted = true }

    function selectPage(page: string): void {
        const normalized = page && page !== "" ? page : "notifications"
        root.activePage = normalized
        if (root.panel)
            root.panel.focusList()
    }

    function openFrom(source: Item): void {
        if (root.interactive || root._openPending)
            return
        root.opener = source
        root.resetInputMethod(Qt.inputMethod)
        if (!root._heldPopupService && root.notificationService) {
            root._heldPopupService = root.notificationService
            root._heldPopupService.holdPopups()
            root._heldPopupService.dismissAllPopups()
        }
        root._openPending = true
        if (root.panel)
            root.beginOpen()
        else
            root._panelArmed = true
    }

    function beginOpen(): void {
        root._openPending = false
        panelMotion.stop()
        root.panel.beginSession(root.activePage)
        root.phase = "opening"
        if (MotionTokens.reducedMotion) {
            root.finishOpen()
            root.readyContent()
        } else {
            panelMotion.easing.type = Easing.OutQuint
            panelMotion.to = 1
            panelMotion.restart()
            contentDelay.restart()
        }
    }

    function finishOpen(): void {
        root.progress = 1
        root.phase = "open"
    }

    function readyContent(): void {
        if (!root.interactive || !root.panel)
            return
        root.panel.contentReady = true
        root.panel.focusList()
    }

    function closeAndRestoreFocus(): void { root.close(true) }
    function closeWithoutFocusRestore(): void { root.close(false) }

    function close(restoreFocus: bool): void {
        if (!restoreFocus)
            root._restoreFocus = false
        if (!root.interactive)
            return
        contentDelay.stop()
        root.panel.contentReady = false
        panelMotion.stop()
        root._restoreFocus = restoreFocus
        root.phase = "closing"
        if (MotionTokens.reducedMotion || root.progress <= 0) {
            root.finishClose()
        } else {
            panelMotion.easing.type = Easing.InQuad
            panelMotion.to = 0
            panelMotion.restart()
        }
    }

    function releasePopups(): void {
        if (!root._heldPopupService)
            return
        root._heldPopupService.releasePopups()
        root._heldPopupService = null
    }

    function resetImmediately(): void {
        root._openPending = false
        root._restoreFocus = false
        root.opener = null
        contentDelay.stop()
        panelMotion.stop()
        if (root.panel) {
            root.panel.contentReady = false
            root.panel.endSession()
        }
        root.progress = 0
        root.phase = "closed"
        root.releasePopups()
    }

    // QInputMethod is exposed as QObject in Qt's QML tooling metadata.
    function resetInputMethod(inputMethod: var): void {
        inputMethod.reset()
    }

    function finishClose(): void {
        const focusTarget = root._restoreFocus ? root.opener : null
        root.resetImmediately()
        root.resetInputMethod(Qt.inputMethod)
        if (focusTarget)
            focusTarget.forceActiveFocus()
        root.closed()
    }

    Component.onDestruction: root.releasePopups()

    // Build the panel on first open and keep its construction out of shell startup.
    Loader {
        id: panelLoader
        anchors.fill: parent
        active: root._panelArmed
        focus: root.interactive
        asynchronous: false
        onLoaded: if (root._openPending) root.beginOpen()
        Keys.onEscapePressed: event => { root.closeAndRestoreFocus(); event.accepted = true }

        sourceComponent: Component {
            // Inject the host inputs before the panel's first session.
            NotificationCenterPanel {
                anchors.fill: parent
                notificationService: root.notificationService
                volumeService: root.volumeService
                networkService: root.networkService
                bluetoothService: root.bluetoothService
                batteryService: root.batteryService
                calendarService: root.calendarService
                uiSettings: root.uiSettings
                saveCallback: root.saveCallback
                activePage: root.activePage
                interactive: root.interactive
                progress: root.progress
                onActivePageSelected: page => root.activePage = page
                onCloseRequested: root.closeAndRestoreFocus()
            }
        }
    }

    // Give initial surface motion the same head start as the settings overlay.
    Timer {
        id: contentDelay
        interval: MotionTokens.settingsContentDelay
        onTriggered: root.readyContent()
    }

    // Use one progress clock for the two layers and the mirrored exit.
    NumberAnimation {
        id: panelMotion
        target: root
        property: "progress"
        duration: MotionTokens.settingsSlide
        onFinished: {
            if (root.phase === "opening")
                root.finishOpen()
            else if (root.phase === "closing")
                root.finishClose()
        }
    }

    // Honor a reduced-motion change even when a reveal is already in flight.
    Connections {
        target: MotionTokens
        function onReducedMotionChanged() {
            if (!MotionTokens.reducedMotion)
                return
            panelMotion.stop()
            contentDelay.stop()
            if (root.phase === "opening")
                root.finishOpen()
            if (root.phase === "open")
                root.readyContent()
            else if (root.phase === "closing")
                root.finishClose()
        }
    }
}
