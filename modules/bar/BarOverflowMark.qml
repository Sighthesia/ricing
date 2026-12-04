import QtQuick
import "../lazerbar"
import "../../services" as Services

// Mark where the center section has omitted whole widgets.
Rectangle {
    id: root

    property bool shown: false

    implicitWidth: LazerTheme.barWidgetHeight
    implicitHeight: LazerTheme.barWidgetHeight
    radius: 0
    color: "transparent"
    visible: shown
    opacity: shown ? 1 : 0
    Accessible.role: Accessible.StaticText
    Accessible.name: Services.Tr.q("widget.barOverflow")

    Behavior on opacity {
        enabled: root.shown && !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.fast }
    }

    // Use the bar's glyph scale so the mark reads alongside widget icons.
    Text {
        anchors.centerIn: parent
        text: "…"
        color: LazerTheme.barIcon
        font.family: Services.SettingsService.uiFontFamily
        font.pixelSize: LazerTheme.barStrokeGlyphSize
        Accessible.ignored: true
    }
}
