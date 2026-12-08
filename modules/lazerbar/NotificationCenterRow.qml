import QtQuick
import Quickshell
import "../../services" as Services

// Render a toast-style history card with separate read and remove targets.
Item {
    id: root

    required property int index
    required property string notificationId
    required property string appName
    required property string summary
    required property string body
    required property string iconSource
    required property double timestamp
    required property bool unread
    required property bool sticky
    property bool selected: false
    property bool interactive: false

    readonly property int cardRadius: 6
    readonly property string resolvedIcon: {
        const src = root.iconSource
        if (!src || src.startsWith("/") || src.includes(":"))
            return src
        return Services.WindowHintService.iconPathForApp(src)
    }
    readonly property string fallbackIcon: Quickshell.iconPath("application-x-executable")
    readonly property date receivedAt: new Date(root.timestamp)
    property bool iconLoadFailed: false
    onResolvedIconChanged: root.iconLoadFailed = false

    signal readRequested()
    signal removeRequested()

    implicitHeight: Math.max(72, contentColumn.height + 24)
    enabled: root.interactive && root.index >= 0
    Accessible.role: Accessible.ListItem
    Accessible.name: [root.appName, root.summary, root.body].filter(Boolean).join(" · ")
    Accessible.onPressAction: root.markRead()

    function markRead(): void {
        if (!root.enabled)
            return
        readFlash.restart()
        root.readRequested()
    }

    function remove(): void {
        if (!root.enabled)
            return
        removeFlash.restart()
        root.removeRequested()
    }

    // Lift the whole toast surface on hover without taking pointer input.
    Rectangle {
        id: surface
        anchors.fill: parent
        radius: root.cardRadius
        color: cardHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
        Behavior on color {
            ColorAnimation { duration: MotionTokens.reducedMotion ? 0 : MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        HoverHandler { id: cardHover; blocking: false }
    }

    // Match the toast's inset app glyph and rounded identity strip.
    Rectangle {
        id: iconStrip
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(40, parent.width)
        radius: root.cardRadius
        color: LazerTheme.notificationRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Image {
            anchors.centerIn: parent
            width: 24
            height: 24
            fillMode: Image.PreserveAspectFit
            source: root.resolvedIcon && !root.iconLoadFailed ? root.resolvedIcon : root.fallbackIcon
            onStatusChanged: {
                if (status === Image.Error && root.resolvedIcon && !root.iconLoadFailed)
                    root.iconLoadFailed = true
            }
        }
    }

    // Overlay unread status without shifting the identity or the copy.
    Rectangle {
        anchors.left: iconStrip.left
        anchors.leftMargin: 2
        anchors.top: iconStrip.top
        anchors.bottom: iconStrip.bottom
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        width: 3
        radius: 1.5
        color: LazerTheme.settingsAccent
        opacity: root.unread ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep the toast's padding and line limits across both rail widths.
    Column {
        id: contentColumn
        anchors.left: iconStrip.right
        anchors.right: removeColumn.left
        anchors.top: parent.top
        anchors.margins: 12
        spacing: 4

        // Combine app identity and history metadata on a single line.
        Item {
            width: contentColumn.width
            height: Math.max(appLabel.implicitHeight, timeLabel.implicitHeight)
            visible: root.appName !== "" || root.timestamp > 0 || root.sticky

            Text {
                id: appLabel
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, stickyDash.x - 6)
                text: root.appName
                textFormat: Text.PlainText
                color: LazerTheme.textMuted
                font.pixelSize: 11
                font.weight: Font.Medium
                elide: Text.ElideRight
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            Rectangle {
                id: stickyDash
                anchors.right: timeLabel.left
                anchors.rightMargin: timeLabel.text !== "" ? 6 : 0
                anchors.verticalCenter: parent.verticalCenter
                width: 8
                height: 3
                radius: 1.5
                color: LazerTheme.settingsAccent
                opacity: root.sticky ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            Text {
                id: timeLabel
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: root.timestamp > 0 ? Qt.formatDateTime(root.receivedAt, "MM-dd HH:mm") : ""
                color: LazerTheme.textMuted
                font.pixelSize: 11
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Keep the title distinct from the quieter body.
        Text {
            width: contentColumn.width
            visible: text !== ""
            text: root.summary
            textFormat: Text.PlainText
            color: LazerTheme.textPrimary
            font.pixelSize: 14
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Text {
            width: contentColumn.width
            visible: text !== ""
            text: root.body
            textFormat: Text.PlainText
            color: LazerTheme.textMuted
            font.pixelSize: 12
            wrapMode: Text.WordWrap
            maximumLineCount: 6
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

    // A tap anywhere before the remove column marks the entry read.
    Item {
        id: readTarget
        anchors.left: parent.left
        anchors.right: removeColumn.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        TapHandler { onTapped: root.markRead() }
    }

    // Keep history click feedback local to the card, without a glow.
    ClickFlash {
        id: readFlash
        z: 1
        anchors.fill: readTarget
        topLeftRadius: root.cardRadius
        bottomLeftRadius: root.cardRadius
        surfaceColor: surface.color
        glow: false
    }

    // Use the toast's full-height close column as the remove target.
    Item {
        id: removeColumn
        z: 2
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 28
        Accessible.role: Accessible.Button
        Accessible.name: Services.Tr.q("notificationCenter.remove")
        Accessible.onPressAction: root.remove()

        Rectangle {
            anchors.fill: parent
            color: "#26000000"
            opacity: removeHover.hovered ? 1 : 0
            Behavior on opacity {
                NumberAnimation { duration: MotionTokens.reducedMotion ? 0 : MotionTokens.fast; easing.type: Easing.OutQuint }
            }
        }

        Text {
            anchors.centerIn: parent
            text: "\u2715"
            color: removeHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
            font.pixelSize: 14
            Behavior on color { ColorAnimation { duration: MotionTokens.reducedMotion ? 0 : MotionTokens.fast } }
        }

        ClickFlash {
            id: removeFlash
            z: 1
            anchors.fill: parent
            topRightRadius: root.cardRadius
            bottomRightRadius: root.cardRadius
            surfaceColor: surface.color
            glow: false
        }

        HoverHandler { id: removeHover; blocking: false }
        TapHandler { onTapped: root.remove() }
    }

    // Keep the keyboard focus ring above the shared toast-style surfaces.
    Rectangle {
        z: 3
        anchors.fill: parent
        enabled: false
        radius: root.cardRadius
        color: "transparent"
        border.color: LazerTheme.settingsAccent
        border.width: 1.5
        opacity: root.selected ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    }
}
