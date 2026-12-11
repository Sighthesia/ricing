import QtQuick

// Shared rail chrome for the settings, launcher, and right system
// sidebars: the rail surface, one TrailIndicator wake on the stable
// 46px+4px header pitch, the x=10 item column, and top/bottom action
// slots. Hosts own their item models (fixed categories, launcher
// entries, right-rail pages with sub-menus) and feed them in as
// content; everything painted identically across rails lives here so
// the three cannot drift apart again. Nav rows themselves are the
// shared LazerSettingsNavItem, whose selected surface is the same
// rectangle as its hover surface.
Item {
    id: root

    property bool expanded: true
    property real expansionProgress: expanded ? 1 : 0
    property int selectedIndex: 0
    // Selection identity for the wake; empty falls back to the index.
    property string selectionKey: ""
    property bool selectionValid: true
    property bool selectionVisible: true
    // Host-owned opacity gate (session active / selection available);
    // the fade easing itself is shared here.
    property real selectionOpacity: 1
    // Y of the item column's first row; the wake target is derived from
    // it and the stable pitch, never from live item geometry.
    property real contentTop: 62

    default property alias content: railColumn.data
    property alias topActions: topSlot.data
    property alias bottomActions: bottomColumn.data
    property alias selectionIndicator: indicator

    // Paint the darker sidebar surface behind every nav element.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // One shared accent strip between entries, carrying the dual-speed
    // wake. Cross-axis is constant across rail widths: the selected row
    // surface starts at root x=12 (column 10 + 2px inset), so the mark
    // keeps a constant 4px padding from it, contracted or expanded.
    // The target is the stable pitch centre: live item y moves while
    // sub-menus collapse above it and must never become the target.
    TrailIndicator {
        id: indicator
        z: 2
        crossAxis: 4
        markLength: 24
        markThickness: 4
        markRadius: 2
        markColor: LazerTheme.settingsAccent
        flashSurface: LazerTheme.settingsRail
        targetCenter: root.contentTop + root.selectedIndex * (46 + 4) + 23
        targetKey: root.selectionKey !== "" ? root.selectionKey : String(root.selectedIndex)
        targetValid: root.selectionValid
        visible: root.selectionVisible
        opacity: root.selectionOpacity

        Behavior on opacity {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
        }
    }

    // Top action slot (back / close), full width at the rail's top edge.
    Item {
        id: topSlot
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 50
    }

    // Item column on the shared rail inset and pitch.
    Column {
        id: railColumn
        x: 10
        y: root.contentTop
        width: Math.max(0, root.width - 20)
        spacing: 4
    }

    // Bottom action slot stack (page actions over the collapse toggle).
    Column {
        id: bottomColumn
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        spacing: 0
    }
}
