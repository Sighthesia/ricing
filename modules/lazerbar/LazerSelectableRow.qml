import QtQuick
import QtQuick.Effects

// One selectable list row: the settings card surface, the selected
// wedge-and-bar accent, an optional leading glyph, the name on the left
// and the state word on the right. Hosts bind label, state and selection
// from their model; the row owns hover, the click flash and the tap, so
// every picker row confirms a tap the same way.
Item {
    id: root

    property string labelText: ""
    property string stateText: ""
    property color stateColor: LazerTheme.textMuted
    property string stateFontFamily: ""
    property bool selected: false
    property string iconSource: ""
    property int iconSize: 14
    property color iconColor: LazerTheme.textMuted
    // Harness-facing names for the inner marks, empty unless a host needs
    // to address them apart from sibling rows.
    property string nameObjectName: ""
    property string stateObjectName: ""
    property string glyphObjectName: ""
    property string selectedBarObjectName: ""
    signal activated()

    readonly property bool hovered: hoverHandler.hovered
    readonly property Item labelItem: nameText
    readonly property Item stateItem: stateTextItem
    readonly property Item glyphItem: glyphEffect
    readonly property bool flashActive: flash.flashActive
    readonly property Item flashOverlayItem: flash.flashOverlayItem
    readonly property Animation flashAnimationItem: flash.flashAnimationItem

    implicitWidth: 244
    implicitHeight: 36
    width: implicitWidth
    height: implicitHeight
    Accessible.role: Accessible.Button
    Accessible.name: root.labelText

    // Keep the card, its selection marks and the flash in one clipped
    // surface, like the rows this component replaces.
    Rectangle {
        id: card
        anchors.fill: parent
        radius: 6
        clip: true
        color: root.selected ? LazerTheme.settingsSelected
            : (hoverHandler.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard)

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        // Right tonal wedge under the state word on the selected row.
        Rectangle {
            id: selectedWedge
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.stateText !== "" ? Math.max(44, stateTextItem.implicitWidth + 24) : 0
            x: parent.width - width + 6
            radius: 6
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.settingsAccent, LazerTheme.lightScheme ? 0.13 : 0.15)
            opacity: root.selected && root.stateText !== "" ? 1 : 0
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * selectedWedge.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // Slanted leading accent anchor on the selected row.
        Rectangle {
            id: selectedBar
            objectName: root.selectedBarObjectName
            x: 5
            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: 20
            radius: 1.5
            antialiasing: true
            color: LazerTheme.settingsAccent
            opacity: root.selected ? 1 : 0
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * selectedBar.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // Optional leading glyph; the source stays hidden and the effect
        // beside it carries the tinted paint.
        Image {
            id: glyphSource
            objectName: root.glyphObjectName
            x: 15
            anchors.verticalCenter: parent.verticalCenter
            width: root.iconSize
            height: root.iconSize
            source: root.iconSource
            fillMode: Image.PreserveAspectFit
            visible: false
        }

        // Recolor the glyph to the host's state color.
        MultiEffect {
            id: glyphEffect
            anchors.fill: glyphSource
            source: glyphSource
            visible: root.iconSource !== ""
            colorization: 1
            colorizationColor: root.iconColor
            Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
        }

        // The name elides against the state word, never under it.
        Text {
            id: nameText
            objectName: root.nameObjectName
            x: root.iconSource !== "" ? 15 + root.iconSize + 8 : 15
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, (root.stateText !== ""
                        ? root.width - stateTextItem.width - 10 : root.width) - x - 8)
            text: root.labelText
            color: LazerTheme.textPrimary
            font.pixelSize: 11
            font.bold: true
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        // What the row is doing, or where it goes, at the right edge.
        Text {
            id: stateTextItem
            objectName: root.stateObjectName
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: root.stateText
            color: root.stateColor
            font.family: root.stateFontFamily !== "" ? root.stateFontFamily : nameText.font.family
            font.pixelSize: 10
            maximumLineCount: 1
        }

        // Confirm an accepted tap on the card the wash covers.
        ClickFlash {
            id: flash
            anchors.fill: parent
            radius: 6
            surfaceColor: LazerTheme.settingsCard
        }
    }

    // Own hover and taps locally so a host list never steals them.
    HoverHandler {
        id: hoverHandler
        enabled: root.enabled
    }
    TapHandler {
        id: tapHandler
        enabled: root.enabled
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: {
            flash.restart()
            root.activated()
        }
    }
}
