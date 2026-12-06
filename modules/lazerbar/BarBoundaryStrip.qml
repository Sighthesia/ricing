import QtQuick

// Vertical boundary rule between two bar groups: a rounded indicator strip
// rather than a hairline divider. The box the rule is drawn in is part of the
// component so every caller reserves the same room around it; `hPadding` is
// that room on each side, and a caller that needs extra separation (the tray's
// boundary, which must mirror the next widget's own glyph padding) adds it to
// its layout box, not here.
Item {
    id: root

    // Rule metrics: crisp 14-degree forward-slash hairline separating bar groups.
    property real thickness: 1.5
    property real length: Math.max(16, LazerTheme.barGlyphSize - 2)
    // SectionRow already provides inter-widget spacing on both sides, so keep
    // the divider's own layout footprint tight around the slash center.
    property real hPadding: 0
    property color color: LazerTheme.shade(LazerTheme.barIcon, 0.22)

    implicitWidth: Math.max(4, Math.ceil(root.thickness + 2)) + root.hPadding * 2
    implicitHeight: root.length

    Rectangle {
        anchors.centerIn: parent
        width: root.thickness
        height: root.length
        radius: 0
        antialiasing: true
        color: root.color
        transform: Matrix4x4 {
            matrix: Qt.matrix4x4(
                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * root.length / 2,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1)
        }

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }
}
