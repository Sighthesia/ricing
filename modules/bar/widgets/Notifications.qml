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
    // What arrived last, named the way the popup names it: the summary, then the
    // body, then the app - a notification with an empty summary still has to say
    // something on the bar.
    readonly property string latestText: {
        const service = Services.NotificationService
        const summary = String(service.latestSummary || "").trim()
        if (summary !== "")
            return summary
        const body = String(service.latestBody || "").trim()
        if (body !== "")
            return body
        return String(service.latestAppName || "").trim()
    }
    // Count over content, revealed only while there is something to report; at
    // rest the pill stays the compact bell.
    readonly property bool readoutShown: root.unread > 0 && root.latestText !== ""

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: Services.NotificationService.dndEnabled = !root.dnd

    implicitWidth: Math.max(LazerTheme.barWidgetHeight, contentRow.implicitWidth + 10)

    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }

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

    // Bell, then the unread count over the newest notification - the same
    // two-line shape the volume and bluetooth pills carry.
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 5

        // Scheme-aware bell (dark in light mode, white in dark mode).
        BarIcon {
            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barGlyphSize
            height: LazerTheme.barGlyphSize
            source: Qt.resolvedUrl("../../lazerbar/icons/bell.svg")
            opacity: root.dnd ? 0.4 : 0.92

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // The count line names unread state, so the sharp accent square is only
        // the fallback for an unread notification with no text to show.
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 5.5
            height: 5.5
            radius: 0
            color: LazerTheme.accentColor
            visible: root.unread > 0 && !root.dnd && !root.readoutShown

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Item {
            id: readoutGroup

            anchors.verticalCenter: parent.verticalCenter
            width: root.readoutShown ? readoutColumn.implicitWidth : 0
            height: readoutColumn.implicitHeight
            clip: true
            visible: width > 0.1
            opacity: root.readoutShown ? 1 : 0

            Behavior on width {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            Column {
                id: readoutColumn

                anchors.verticalCenter: parent.verticalCenter
                spacing: 1

                Text {
                    text: root.unread
                    color: root.dnd ? LazerTheme.textMuted : LazerTheme.accentColor
                    font.family: Services.SettingsService.monoFontFamily
                    font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                    font.bold: true

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                // Scrolls rather than elides, like the bluetooth device name: a
                // notification's own heading is often the whole message on the
                // bar, so cutting it at the cap would hide the part that matters.
                MarqueeLabel {
                    text: root.latestText
                    maxWidth: 56
                    textColor: LazerTheme.barSubtitle
                    textStyle: Text.Outline
                    textStyleColor: LazerTheme.barSubtitleOutline
                    fontFamily: Services.SettingsService.monoFontFamily
                    pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                }
            }
        }
    }

}
