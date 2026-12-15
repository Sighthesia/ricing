import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
import "../../services" as Services

// Create one non-exclusive notification host for every compositor screen.
Variants {
    id: root
    model: Quickshell.screens

    // Keep notification geometry local to the screen and out of the bar layout.
    Scope {
        id: screenScope
        required property var modelData

        // Commit only the visible stack bounds to the input mask; keep the
        // window a full screen column plus a left fly-out reserve so flung
        // cards are not clipped by the layer surface edge mid-fall.
        PanelWindow {
            id: notificationWindow
            screen: screenScope.modelData
            visible: !(Services.NativeBridge.barActive && Services.NativeBridge.barNoticesRequested)
            color: "transparent"
            WlrLayershell.namespace: "afloat-notifications"
            implicitWidth: notificationStack.implicitWidth + 560
            implicitHeight: Math.max(1, screenScope.modelData.height)
            exclusionMode: ExclusionMode.Ignore

            // The four margins, named once: the anchors below and the
            // screen-space position both read them, so the two can never
            // disagree about where this window actually is.
            readonly property real marginTop: Services.NotificationService.notificationTop
                ? (Services.SettingsService.bar.position === "top"
                   ? Math.max(8, Number(Services.SettingsService.bar.height) + 12) : 16) : 8
            readonly property real marginBottom: Services.NotificationService.notificationBottom
                ? (Services.SettingsService.bar.position === "bottom"
                   ? Math.max(8, Number(Services.SettingsService.bar.height) + 12) : 16) : 8
            readonly property real marginLeft: Services.NotificationService.notificationLeft ? 16 : 8
            readonly property real marginRight: Services.NotificationService.notificationRight ? 16 : 8

            readonly property real screenWidth: Number(screenScope.modelData ? screenScope.modelData.width : 0)
            readonly property real screenHeight: Number(screenScope.modelData ? screenScope.modelData.height : 0)

            // Where this window sits on its output, in screen coordinates. The
            // shared glow ring is positioned in screen coordinates and
            // `mapToGlobal` is per-window, so a right-anchored host would
            // otherwise report its own window-local zero as the screen edge and
            // every projection would be off by the width of this window. This
            // window sets its own anchors, so it is the only place that knows.
            readonly property real windowScreenX: Number(screenScope.modelData ? screenScope.modelData.x : 0)
                + (Services.NotificationService.notificationLeft
                   ? marginLeft
                   : screenWidth - marginRight - implicitWidth)
            readonly property real windowScreenY: Number(screenScope.modelData ? screenScope.modelData.y : 0)
                + (Services.NotificationService.notificationTop
                   ? marginTop
                   : screenHeight - marginBottom - implicitHeight)
            anchors {
                top: Services.NotificationService.notificationTop
                bottom: Services.NotificationService.notificationBottom
                right: Services.NotificationService.notificationRight
                left: Services.NotificationService.notificationLeft
            }
            margins {
                top: notificationWindow.marginTop
                bottom: notificationWindow.marginBottom
                left: notificationWindow.marginLeft
                right: notificationWindow.marginRight
            }
            mask: Region { item: notificationStack.implicitHeight > 0 ? notificationStack : null }

            // Publish the claimed region in screen coordinates for diagnostics.
            // Without this, "the pointer was stolen by another surface" stays an
            // assumption; with it, a departure landing inside this rect names the
            // thief — which is how the notification theory was ruled out (the
            // failure happened with no notification on screen at all).
            // Note this host does NOT stand down for the bar popup: the
            // notification host and the popup share the Top layer, but the
            // surface that actually covers the tray column is afloat-bar, which
            // is on the Overlay layer and so above both.
            function publishClaimedRegion() {
                if (!notificationWindow.visible || notificationStack.implicitHeight <= 0) {
                    PopupInputArbitration.releaseInputRegion()
                    return
                }
                var o = mapToItem(null, notificationStack.x, notificationStack.y)
                PopupInputArbitration.claimInputRegion(o.x, o.y,
                    notificationStack.width, notificationStack.height)
            }
            onVisibleChanged: publishClaimedRegion()

            // Re-publish whenever the claimed rect moves or resizes. A card
            // appearing is exactly the moment the region becomes non-empty and
            // the compositor re-evaluates pointer focus, so a stale rect here
            // would name the wrong thief at the wrong time.
            Connections {
                target: notificationStack
                function onXChanged() { notificationWindow.publishClaimedRegion() }
                function onYChanged() { notificationWindow.publishClaimedRegion() }
                function onWidthChanged() { notificationWindow.publishClaimedRegion() }
                function onImplicitHeightChanged() { notificationWindow.publishClaimedRegion() }
            }

            // Stack only the cards; the stack keeps its content height so the
            // input mask stays limited to visible notification cards. It hugs
            // whichever horizontal edge the host surface is pinned to, so the
            // extra fly-out reserve stays transparent on the fling side.
            LazerNotificationStack {
                id: notificationStack
                // Inset from whichever edge this stack hugs, by the reach of a
                // card's entry halo. Anchored flush, that halo falls outside the
                // layer surface and the compositor cuts it: the light along that
                // one side does not exist, which reads as a card lit on three
                // sides only.
                anchors.top: Services.NotificationService.notificationTop ? parent.top : undefined
                anchors.bottom: Services.NotificationService.notificationBottom ? parent.bottom : undefined
                anchors.right: Services.NotificationService.notificationRight ? parent.right : undefined
                anchors.left: Services.NotificationService.notificationLeft ? parent.left : undefined
                anchors.topMargin: Services.NotificationService.notificationTop ? notificationStack.popupGlowInset : 0
                anchors.bottomMargin: Services.NotificationService.notificationBottom ? notificationStack.popupGlowInset : 0
                anchors.rightMargin: Services.NotificationService.notificationRight ? notificationStack.popupGlowInset : 0
                anchors.leftMargin: Services.NotificationService.notificationLeft ? notificationStack.popupGlowInset : 0
                stackAtTop: Services.NotificationService.notificationTop
                popupModel: Services.NotificationService.popupList
                // One glow for the whole shell: the card triggers the shared
                // ring and reveals the slice crossing it, and the bar answers
                // the same event with the slice crossing the bar.
                glowPulse: Services.RipplePulseService
                glowEnabled: Services.SettingsService.appearance.ripplePulseEnabled !== false
                screenWidth: notificationWindow.screenWidth
                screenHeight: notificationWindow.screenHeight
                hostScreenX: notificationWindow.windowScreenX
                hostScreenY: notificationWindow.windowScreenY
                onPopupDismissRequested: notifId => Services.NotificationService.dismissPopup(notifId)
                onPopupActionRequested: (notifId, identifier) =>
                    Services.NotificationService.invokePopupAction(notifId, identifier)

                // Expired popups leave with the same fling as a manual close;
                // entries without a live delegate are dropped immediately.
                Connections {
                    target: Services.NotificationService
                    function onPopupCloseRequested(notifId) {
                        if (!notificationStack.closeAnimated(notifId))
                            Services.NotificationService.dismissPopup(notifId)
                    }
                }
            }
        }
    }
}
