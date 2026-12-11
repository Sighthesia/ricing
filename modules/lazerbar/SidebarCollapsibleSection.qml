import QtQuick
import QtQuick.Effects

// Collapsible section block for spacious flat-scrolling sidebar pages.
// Square-edged header with title, optional summary readout, rotating chevron,
// ClickFlash confirmation, and a clipped height-animated body drawer.
Item {
    id: root

    property string title: ""
    property string summaryText: ""
    property color summaryColor: LazerTheme.textMuted
    property string summaryFontFamily: ""
    property bool expanded: true
    property bool interactive: true
    property real bodySpacing: 6
    default property alias content: bodyColumn.data

    implicitWidth: 360
    implicitHeight: header.height + bodyDrawer.height
    height: implicitHeight

    // Clickable square-edged section header matching LazerSettingsSection.
    Rectangle {
        id: header
        width: root.width
        height: 32
        radius: 0
        color: headerHover.hovered
            ? LazerTheme.settingsRowHover
            : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        // Leading accent tick indicating expanded state.
        Rectangle {
            x: 2
            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: root.expanded ? 14 : 6
            radius: 1.5
            color: root.expanded ? LazerTheme.accentColor : LazerTheme.textMuted
            Behavior on height {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Text {
            id: titleText
            x: 11
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, summaryTextItem.x - x - 8)
            text: root.title
            color: headerHover.hovered || root.expanded ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
            font.pixelSize: 12
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Text {
            id: summaryTextItem
            anchors.right: chevronSlot.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: visible ? Math.min(implicitWidth, 140) : 0
            visible: root.summaryText !== ""
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
            text: root.summaryText
            color: root.summaryColor
            font.family: root.summaryFontFamily
            font.pixelSize: 11
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Item {
            id: chevronSlot
            anchors.right: parent.right
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            width: 14
            height: 14

            Image {
                id: chevronImg
                anchors.fill: parent
                source: "icons/chevron-down.svg"
                fillMode: Image.PreserveAspectFit
                visible: false
            }

            MultiEffect {
                anchors.fill: chevronImg
                source: chevronImg
                colorization: 1
                colorizationColor: headerHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                rotation: root.expanded ? 0 : -90
                Behavior on rotation {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                }
                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Bottom hairline separating header from body when collapsed or expanded.
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: LazerTheme.divider
            opacity: 0.65
        }

        ClickFlash {
            id: headerFlash
            anchors.fill: parent
            radius: 0
            surfaceColor: LazerTheme.settingsSection
        }

        HoverHandler { id: headerHover; enabled: root.interactive }
        TapHandler {
            enabled: root.interactive
            onTapped: {
                headerFlash.restart()
                root.expanded = !root.expanded
            }
        }
    }

    // Smoothly expanding/collapsing clipped body drawer.
    Item {
        id: bodyDrawer
        y: header.height
        width: root.width
        readonly property real targetHeight: root.expanded ? bodyColumn.implicitHeight + 8 : 0
        height: targetHeight
        visible: root.expanded || height > 0.5
        clip: true

        Behavior on height {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
        }

        Column {
            id: bodyColumn
            y: 8
            width: bodyDrawer.width
            spacing: root.bodySpacing
            opacity: bodyDrawer.targetHeight > 0
                ? Math.min(1, bodyDrawer.height / Math.min(bodyDrawer.targetHeight, 48))
                : Math.min(1, bodyDrawer.height / 48)
        }
    }
}
