import QtQuick
import "../lazerbar"
import "../../services" as Services

// Mark omitted widgets or an omitted run inside a widget.
Rectangle {
    id: root

    property bool shown: false
    property bool inline: false

    implicitWidth: inline ? 24 : LazerTheme.barWidgetHeight
    implicitHeight: LazerTheme.barWidgetHeight
    // Release the inline slot only once its ink has faded, and ease the width so
    // the run beside it closes instead of jumping a mark's width.
    width: inline && !shown ? 0 : implicitWidth
    Behavior on width {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
    }
    radius: 0
    color: "transparent"
    visible: shown || (inline && opacity > 0)
    opacity: shown ? 1 : 0
    Accessible.role: Accessible.StaticText
    Accessible.name: Services.Tr.q("widget.barOverflow")
    Accessible.ignored: !shown

    Behavior on opacity {
        enabled: (root.inline || root.shown) && !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
    }

    // Use the bar's glyph scale so the mark reads alongside widget icons.
    Text {
        anchors.verticalCenter: parent.verticalCenter
        x: (root.implicitWidth - width) / 2
        text: "…"
        color: LazerTheme.barIcon
        font.family: Services.SettingsService.uiFontFamily
        font.pixelSize: LazerTheme.barStrokeGlyphSize
        Accessible.ignored: true
    }
}
