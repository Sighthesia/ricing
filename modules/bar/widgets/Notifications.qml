import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Notification bell with an unread diamond and do-not-disturb toggle.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property bool dnd: Services.NotificationService.dndEnabled
    readonly property int unread: Services.NotificationService.unreadCount

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: Services.NotificationService.dndEnabled = !root.dnd

    implicitWidth: Math.max(30, LazerTheme.barWidgetHeight - 8)

    // Build hover intent payload for the two-layer popup.
    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        // Unread count only. Do-not-disturb already names itself on the body's
        // own button, so repeating it here said the same word twice.
        var summaryText = root.unread > 0
            ? Services.Tr.n("cc.notifications.unread", root.unread)
            : Services.Tr.q("cc.notifications.noUnread")
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.notifications"),
            iconSource: Qt.resolvedUrl("../../lazerbar/icons/bell.svg"),
            tintIcon: true,
            summary: summaryText,
            actionKind: "notifications",
            anchorX: centerX,
            payload: {
                dndEnabled: Services.NotificationService.dndEnabled,
                unreadCount: Services.NotificationService.unreadCount,
                notificationService: Services.NotificationService,
                onToggleDnd: function() { Services.NotificationService.dndEnabled = !Services.NotificationService.dndEnabled },
                onMarkAllRead: function() { Services.NotificationService.markAllRead() }
            }
        }
    }

    onHoveredChanged: {
        if (hovered) popupRequested(buildHoverIntent())
        else popupCloseRequested()
    }

    // Update anchor while the bar layout moves.
    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

    Row {
        id: bellHost

        anchors.centerIn: parent
        spacing: 4

        // Scheme-aware bell (dark in light mode, white in dark mode).
        BarIcon {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(15, LazerTheme.barStrokeGlyphSize - 4)
            height: Math.max(15, LazerTheme.barStrokeGlyphSize - 4)
            source: Qt.resolvedUrl("../../lazerbar/icons/bell.svg")
            opacity: root.dnd ? 0.4 : 0.92

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // Unread state uses a sharp accent diamond tucked neatly beside the bell.
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 5.5
            height: 5.5
            radius: 0
            rotation: 45
            color: LazerTheme.accentColor
            visible: root.unread > 0 && !root.dnd

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

}
