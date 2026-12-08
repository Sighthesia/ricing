import QtQuick
import QtQuick.Effects
import Quickshell
import "../../services" as Services

// Display one history entry with independent read and remove targets.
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

    implicitHeight: Math.max(60, copy.implicitHeight + 16, timestampColumn.implicitHeight + 16)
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

    // Lift the card on hover without including the remove target.
    Rectangle {
        id: surface
        anchors.fill: parent
        radius: root.cardRadius
        color: readHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Set the app glyph on the darker identity strip used by notification toasts.
    Rectangle {
        id: identity
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(40, parent.width)
        topLeftRadius: root.cardRadius
        bottomLeftRadius: root.cardRadius
        color: LazerTheme.notificationRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        // Fall back if the submitted URI or theme icon cannot load.
        Image {
            anchors.centerIn: parent
            width: 22
            height: 22
            fillMode: Image.PreserveAspectFit
            source: root.resolvedIcon && !root.iconLoadFailed ? root.resolvedIcon : root.fallbackIcon
            onStatusChanged: {
                if (status === Image.Error && root.resolvedIcon && !root.iconLoadFailed)
                    root.iconLoadFailed = true
            }
        }
    }

    // Fade the unread strip in place rather than shifting the icon and copy.
    Rectangle {
        anchors.left: parent.left
        anchors.leftMargin: 2
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        width: 3
        radius: 1.5
        color: LazerTheme.settingsAccent
        opacity: root.unread ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep long messages readable without letting any one row dominate the list.
    Column {
        id: copy
        anchors.left: identity.right
        anchors.leftMargin: 8
        anchors.top: parent.top
        anchors.topMargin: 8
        width: Math.max(0, timestampColumn.x - x - 8)
        spacing: 2

        Text {
            width: parent.width
            visible: text !== ""
            text: root.appName
            textFormat: Text.PlainText
            color: LazerTheme.textMuted
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 11
            font.weight: Font.Medium
            elide: Text.ElideRight
        }
        Text {
            width: parent.width
            visible: text !== ""
            text: root.summary
            textFormat: Text.PlainText
            color: LazerTheme.textPrimary
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 13
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            maximumLineCount: 1
        }
        Text {
            width: parent.width
            visible: text !== ""
            text: root.body
            textFormat: Text.PlainText
            color: LazerTheme.barSubtitle
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 12
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
    }

    // Align the local date and time into a quiet right-hand column.
    Column {
        id: timestampColumn
        anchors.right: removeButton.left
        anchors.rightMargin: 8
        anchors.top: parent.top
        anchors.topMargin: 8
        width: Math.max(dateText.implicitWidth, timeText.implicitWidth)
        spacing: 2
        visible: root.timestamp > 0

        Text {
            id: dateText
            width: timestampColumn.width
            horizontalAlignment: Text.AlignRight
            text: Qt.formatDateTime(root.receivedAt, "MM-dd")
            color: LazerTheme.textMuted
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 11
        }
        Text {
            id: timeText
            width: timestampColumn.width
            horizontalAlignment: Text.AlignRight
            text: Qt.formatDateTime(root.receivedAt, "HH:mm")
            color: LazerTheme.textMuted
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 11
        }
    }

    // Reserve the top-right detail for pinned status, not the remove affordance.
    Rectangle {
        anchors.right: parent.right
        anchors.rightMargin: 7
        anchors.top: parent.top
        anchors.topMargin: 7
        width: 8
        height: 3
        radius: 1.5
        color: LazerTheme.settingsAccent
        opacity: root.sticky ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Stop the read hit region at the start of the separate remove column.
    Item {
        id: readTarget
        anchors.left: parent.left
        anchors.right: removeButton.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        HoverHandler { id: readHover; blocking: false }
        TapHandler { onTapped: root.markRead() }
    }

    // Confirm a read in the card's own surface; ClickFlash owns its halo.
    ClickFlash {
        id: readFlash
        z: 1
        anchors.fill: readTarget
        topLeftRadius: root.cardRadius
        bottomLeftRadius: root.cardRadius
        surfaceColor: surface.color
    }

    // Remove just this entry; the sibling read target never sees this tap.
    Item {
        id: removeButton
        z: 2
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        width: 28
        height: 28
        scale: removeTap.pressed && !MotionTokens.reducedMotion ? MotionTokens.pressScale : 1
        Accessible.role: Accessible.Button
        Accessible.name: Services.Tr.q("notificationCenter.remove")
        Accessible.onPressAction: root.remove()
        Behavior on scale {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast }
        }

        // Highlight the control independently of the card.
        Rectangle {
            id: removeSurface
            anchors.fill: parent
            radius: root.cardRadius
            color: removeHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Paint the shared close glyph in the card's foreground tones.
        Image {
            id: removeIcon
            anchors.centerIn: parent
            width: 14
            height: 14
            source: "icons/close.svg"
        }
        MultiEffect {
            anchors.fill: removeIcon
            source: removeIcon
            colorization: 1
            colorizationColor: removeHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
            Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Keep the removal flash visible as the ListView fades the card out.
        ClickFlash {
            id: removeFlash
            z: 1
            anchors.fill: removeSurface
            radius: removeSurface.radius
            surfaceColor: surface.color
        }

        HoverHandler { id: removeHover }
        TapHandler { id: removeTap; onTapped: root.remove() }
    }

    // Draw keyboard selection above the icon strip and button without taking input.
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
