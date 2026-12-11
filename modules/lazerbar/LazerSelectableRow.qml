import QtQuick
import QtQuick.Effects

// One selectable list row: the settings card surface, an optional leading
// glyph, the name on the left and the state word/icon on the right. Selection
// reads as card highlight plus a trailing check, never a leading bar, so
// a selected row cannot be mistaken for a section header. Hosts bind
// label, state and selection from their model; the row owns hover, the
// click flash and the tap, so every picker row confirms a tap the same way.
Item {
    id: root

    property string labelText: ""
    property string stateText: ""
    property color stateColor: LazerTheme.textMuted
    // Optional trailing state icon (mute, disconnect) between the state
    // word and the selection check; hosts resolve the source themselves.
    property string stateIconSource: ""
    property color stateIconColor: LazerTheme.textMuted
    property string stateFontFamily: ""
    property bool selected: false
    // Completed-task reading of the row: the label strikes through and quiets
    // down beside the selection check, so "done" survives a glance anywhere
    // in the list rather than only at the trailing mark.
    property bool labelDone: false
    property string iconSource: ""
    property int iconSize: 14
    property color iconColor: LazerTheme.textMuted
    // Harness-facing names for the inner marks, empty unless a host needs
    // to address them apart from sibling rows.
    property string nameObjectName: ""
    property string stateObjectName: ""
    property string glyphObjectName: ""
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
    // surface, like the rows this component replaces. Hover is the rail
    // row-hover wash, not settingsCardHover: this row has no edge, and in
    // the dark palette cardHover resolves to the section tone it sits on,
    // which made hover invisible (see LazerSettingsActionButton).
    Rectangle {
        id: card
        anchors.fill: parent
        radius: 6
        clip: true
        color: root.selected ? LazerTheme.settingsSelected
            : (hoverHandler.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsCard)

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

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
                        ? stateTextItem.x
                        : (root.stateIconSource !== ""
                            ? stateIconSlot.x
                            : (root.selected ? checkSlot.x : root.width))) - x - 8)
            text: root.labelText
            color: root.labelDone ? LazerTheme.textMuted : LazerTheme.textPrimary
            font.pixelSize: 11
            font.bold: true
            font.strikeout: root.labelDone
            elide: Text.ElideRight
            maximumLineCount: 1

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // What the row is doing, or where it goes, at the right edge.
        Text {
            id: stateTextItem
            objectName: root.stateObjectName
            anchors.right: stateIconSlot.left
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            text: root.stateText
            color: root.stateColor
            font.family: root.stateFontFamily !== "" ? root.stateFontFamily : nameText.font.family
            font.pixelSize: 10
            maximumLineCount: 1
        }

        // Optional trailing state icon between the state word and the check.
        // Collapses to zero width without a source, like the check slot.
        Item {
            id: stateIconSlot
            anchors.right: checkSlot.left
            anchors.verticalCenter: parent.verticalCenter
            width: root.stateIconSource !== "" ? 16 : 0
            height: 16

            Behavior on width {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }

            Image {
                id: stateIconSourceImg
                anchors.fill: parent
                source: root.stateIconSource
                fillMode: Image.PreserveAspectFit
                visible: false
            }

            MultiEffect {
                anchors.fill: stateIconSourceImg
                source: stateIconSourceImg
                visible: root.stateIconSource !== ""
                colorization: 1
                colorizationColor: root.stateIconColor
            }
        }

        // Trailing check marking the selected row, beside the state word.
        // The slot collapses to zero width when unselected (its 4px edge
        // margin plus the state's 6px gap keep the old 10px state inset),
        // so only selection changes the row's trailing layout.
        Item {
            id: checkSlot
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: root.selected ? 16 : 0
            height: 16
            opacity: root.selected ? 1 : 0

            Behavior on width {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            Image {
                id: checkSource
                anchors.fill: parent
                source: Qt.resolvedUrl("icons/check.svg")
                fillMode: Image.PreserveAspectFit
                visible: false
            }

            MultiEffect {
                anchors.fill: checkSource
                source: checkSource
                colorization: 1
                colorizationColor: LazerTheme.settingsAccent
            }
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
