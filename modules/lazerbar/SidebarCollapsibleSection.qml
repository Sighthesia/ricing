import QtQuick
import QtQuick.Effects

// Settings-style collapsible & drag-reorderable section card for flat-scrolling
// sidebar pages. Click on the header toggles collapse; press-dragging the
// right-side grip handle past a threshold reorders the section inside its
// parent SidebarSectionHost.
Item {
    id: root

    property string sectionKey: ""
    property string title: ""
    property string iconSource: ""
    property string summaryText: ""
    property color summaryColor: LazerTheme.textMuted
    property string summaryFontFamily: ""
    property bool expanded: true
    property bool interactive: true
    property bool draggable: false
    property bool dragging: false
    property bool animatePosition: false
    property real bodySpacing: 6
    default property alias content: bodyColumn.data

    signal dragStarted(string key)
    signal dragMoved(string key, real headerCenterY)
    signal dragEnded(string key)

    implicitWidth: 360
    implicitHeight: header.height + bodyDrawer.height
    height: implicitHeight
    z: root.dragging ? 20 : 1
    // No Behavior on opacity: hosts bind it to the page wave clock, and
    // smoothing that clock lags its reset to 0 (the full section flashes
    // before vanishing, then the stagger entrance catches up).
    opacity: root.dragging ? 0.94 : 1

    // Only animate y during drag/sub-menu reorders so sibling height changes stay
    // frame-locked in sync with bodyDrawer.height.
    Behavior on y {
        enabled: !MotionTokens.reducedMotion && !root.dragging && root.animatePosition
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
    }

    // Unified square-edged category surface matching LazerSettingsSection.
    Rectangle {
        id: sectionSurface
        anchors.fill: parent
        radius: 0
        color: LazerTheme.settingsSection
        border.width: root.dragging ? 1 : 0
        border.color: LazerTheme.accentColor
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Clickable & draggable category header directly on the section surface.
    // The highlight itself is inset from the left edge (bar 3px + 4px
    // padding) so the expanded-state bar sits outside it, on the surface.
    Rectangle {
        id: header
        anchors.left: parent.left
        anchors.leftMargin: 7
        anchors.right: parent.right
        height: 40
        radius: 0
        color: root.dragging
            ? LazerTheme.settingsSelected
            : (headerMouse.containsMouse
                ? LazerTheme.settingsRowHover
                : LazerTheme.shade(LazerTheme.settingsRowHover, 0))
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        // Right-side drag handle zone, right of the chevron: only presses that
        // start here can reorder. Zero width when reordering is disabled, so
        // the chevron keeps its old edge position either way.
        Item {
            id: dragHandle
            anchors.right: parent.right
            anchors.rightMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            width: root.draggable ? 24 : 0
            height: parent.height
            visible: root.draggable

            // Subtle 2x3 drag-grip dots marking the handle zone.
            Grid {
                id: gripDots
                anchors.centerIn: parent
                columns: 2
                spacing: 2
                opacity: root.dragging ? 1
                    : ((headerMouse.containsMouse && headerMouse.mouseX >= dragHandle.x) ? 0.85 : 0.32)
                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

                Repeater {
                    model: 6
                    Rectangle {
                        width: 2
                        height: 2
                        radius: 1
                        color: root.dragging ? LazerTheme.accentColor : LazerTheme.textMuted
                    }
                }
            }
        }

        // Category icon matching the rail sub-menu icon.
        Item {
            id: iconSlot
            x: 5
            anchors.verticalCenter: parent.verticalCenter
            width: root.iconSource !== "" ? 14 : 0
            height: 14
            visible: root.iconSource !== ""

            Image {
                id: headerIconImg
                anchors.fill: parent
                source: root.iconSource
                fillMode: Image.PreserveAspectFit
                visible: false
            }

            MultiEffect {
                anchors.fill: headerIconImg
                source: headerIconImg
                colorization: 1
                colorizationColor: root.dragging || headerMouse.containsMouse || root.expanded
                    ? LazerTheme.accentColor : LazerTheme.textMuted
                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        Text {
            id: titleText
            x: 5 + (root.iconSource !== "" ? 21 : 0)
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, summaryTextItem.x - x - 8)
            text: root.title
            color: headerMouse.containsMouse || root.expanded || root.dragging
                ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
            font.pixelSize: 13
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        TextMetrics {
            id: summaryMetrics
            font: summaryTextItem.font
            text: root.summaryText
        }

        Text {
            id: summaryTextItem
            anchors.right: chevronSlot.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: visible ? Math.min(Math.ceil(summaryMetrics.width) + 2, 136) : 0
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
            anchors.right: dragHandle.left
            anchors.rightMargin: root.draggable ? 2 : 8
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
                colorizationColor: headerMouse.containsMouse ? LazerTheme.textPrimary : LazerTheme.textMuted
                rotation: root.expanded ? 0 : -90
                Behavior on rotation {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                }
                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Subtle hairline separating header from body when expanded.
        Rectangle {
            anchors.left: parent.left
            anchors.leftMargin: 3
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.bottom: parent.bottom
            height: 1
            color: LazerTheme.divider
            opacity: root.expanded && !root.dragging ? 0.55 : 0
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        ClickFlash {
            id: headerFlash
            anchors.fill: parent
            radius: 0
            surfaceColor: LazerTheme.settingsSection
        }

        // Unified click-to-toggle + grip-zone press-drag reorder handler.
        // Reorder only starts from presses inside the right handle zone;
        // a plain release anywhere on the header toggles collapse.
        MouseArea {
            id: headerMouse
            anchors.fill: parent
            enabled: root.interactive
            hoverEnabled: true
            preventStealing: root.dragging
            cursorShape: root.dragging
                ? Qt.ClosedHandCursor
                : ((root.draggable && containsMouse && mouseX >= dragHandle.x)
                    ? Qt.OpenHandCursor : Qt.PointingHandCursor)

            property real pressParentY: 0
            property real startSectionY: 0
            property bool pressInDragZone: false

            onPressed: function (mouse) {
                var pt = headerMouse.mapToItem(root.parent, mouse.x, mouse.y)
                pressParentY = pt.y
                startSectionY = root.y
                pressInDragZone = root.draggable && mouse.x >= dragHandle.x
            }

            onPositionChanged: function (mouse) {
                if (!pressed || !pressInDragZone || !root.draggable || root.sectionKey === "")
                    return
                var pt = headerMouse.mapToItem(root.parent, mouse.x, mouse.y)
                var dy = pt.y - pressParentY
                if (!root.dragging && Math.abs(dy) >= 6) {
                    root.dragging = true
                    root.dragStarted(root.sectionKey)
                }
                if (root.dragging) {
                    root.y = Math.max(0, startSectionY + dy)
                    root.dragMoved(root.sectionKey, root.y + header.height / 2)
                }
            }

            onReleased: {
                if (root.dragging) {
                    root.dragging = false
                    root.dragEnded(root.sectionKey)
                } else {
                    headerFlash.restart()
                    root.expanded = !root.expanded
                }
            }

            onCanceled: {
                if (root.dragging) {
                    root.dragging = false
                    root.dragEnded(root.sectionKey)
                }
            }
        }
    }

    // Leading accent bar indicating expanded state, parked on the section
    // surface left of the header highlight rectangle with padding.
    Rectangle {
        x: 0
        anchors.verticalCenter: header.verticalCenter
        width: 3
        height: root.expanded ? 18 : 6
        radius: 1.5
        color: root.expanded || root.dragging ? LazerTheme.accentColor : LazerTheme.textMuted
        Behavior on height {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Smoothly expanding/collapsing clipped body drawer padded inside the category card.
    Item {
        id: bodyDrawer
        y: header.height
        width: root.width
        readonly property real targetHeight: root.expanded ? bodyColumn.implicitHeight + 18 : 0
        height: targetHeight
        visible: root.expanded || height > 0.5
        clip: true

        Behavior on height {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
        }

        Column {
            id: bodyColumn
            x: 10
            y: 8
            width: Math.max(0, bodyDrawer.width - 20)
            spacing: root.bodySpacing
        }
    }

    // Whole-block click flash after a rail jump lands here: the shared
    // ClickFlash wash over the section surface, non-interactive.
    ClickFlash {
        id: sectionFlash
        z: 4
        anchors.fill: parent
        radius: 0
        surfaceColor: LazerTheme.settingsSection
    }

    function flashSection() {
        sectionFlash.restart()
    }
}
