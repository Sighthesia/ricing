import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Notification-center entry with an unread readout and DND hover actions.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property bool dnd: Services.NotificationService.dndEnabled
    readonly property int unread: Services.NotificationService.unreadCount
    // The newest notification's source, worn by the count on the first line: a
    // notification's body is usually long, so the name that identifies it belongs
    // where it costs no room, and the scrolling line keeps the message itself.
    readonly property string latestApp: String(Services.NotificationService.latestAppName || "")
        .replace(/\s+/g, " ").trim()
    // What arrived last, the readable part of it: summary and body, joined the way
    // the notifier wrote them. A level that repeats the one before it is dropped
    // rather than said twice.
    readonly property string latestText: root._composeLatest(
        Services.NotificationService.latestSummary,
        Services.NotificationService.latestBody)

    function _composeLatest(summary, body) {
        const parts = []
        const levels = [summary, body]
        for (let i = 0; i < levels.length; i++) {
            // Bodies arrive with the sender's own line breaks; the bar's line is
            // one line, so they collapse to spaces here and the marquee scrolls
            // what is left. Capped because a body can be a whole paragraph.
            const text = String(levels[i] == null ? "" : levels[i]).replace(/\s+/g, " ").trim()
            if (text === "")
                continue
            let duplicate = false
            for (let j = 0; j < parts.length; j++)
                duplicate = duplicate || parts[j].toLowerCase() === text.toLowerCase()
            if (!duplicate)
                parts.push(text)
        }
        const joined = parts.join(" \u00b7 ")
        return joined.length > 120 ? joined.slice(0, 119) + "\u2026" : joined
    }
    // The count keeps the accent - it is the one number on this pill - while the
    // app it came from is read in the bar's own primary text, so the line holds
    // one loud element and one quiet one instead of two hues.
    readonly property color primaryInk: root.dnd ? LazerTheme.textMuted : LazerTheme.accentColor
    readonly property color appInk: root.dnd ? LazerTheme.textMuted : LazerTheme.textPrimary
    // Count over content, revealed only while there is something to report; at
    // rest the pill stays the compact bell.
    readonly property bool readoutShown: root.unread > 0
        && (root.latestText !== "" || root.latestApp !== "")

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: NotificationCenterBridge.requestOpen(root.screenName, root, "notifications")
    onMiddleClicked: Services.NotificationService.dndEnabled = !Services.NotificationService.dndEnabled
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: Services.Tr.q("widget.notifications")
    Accessible.onPressAction: root.clicked()

    Keys.onPressed: event => {
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
            root.restartFlash()
            root.clicked()
            event.accepted = true
        }
    }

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

                // Count, a middot, then the app it came from - one line, one ink.
                Row {
                    id: primaryLine

                    spacing: 0

                    Text {
                        text: root.unread
                        color: root.primaryInk
                        font.family: Services.SettingsService.monoFontFamily
                        font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                        font.bold: true

                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Text {
                        visible: root.latestApp !== ""
                        text: " \u00b7 "
                        color: root.appInk
                        font.family: Services.SettingsService.monoFontFamily
                        font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                    }

                    Text {
                        id: latestAppLabel

                        width: Math.min(implicitWidth, 56)
                        visible: root.latestApp !== ""
                        text: root.latestApp
                        color: root.appInk
                        font.family: Services.SettingsService.monoFontFamily
                        font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                }

                // Scrolls rather than elides, like the bluetooth device name: a
                // notification's own heading is often the whole message on the
                // bar, so cutting it at the cap would hide the part that matters.
                MarqueeLabel {
                    text: root.latestText
                    visible: root.latestText !== ""
                    // Never narrower than the count line above it: a scrolling line
                    // shorter than the block it belongs to reads as a second,
                    // smaller statement rather than as the message.
                    maxWidth: Math.max(56, primaryLine.implicitWidth)
                    textColor: LazerTheme.barSubtitle
                    textStyle: Text.Outline
                    textStyleColor: LazerTheme.barSubtitleOutline
                    fontFamily: Services.SettingsService.monoFontFamily
                    pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                }
            }
        }
    }

}
