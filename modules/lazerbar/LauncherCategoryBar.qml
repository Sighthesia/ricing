import QtQuick
import "../../services" as Services

// Category lens for the launcher: one segmented tab per category of the
// active mode plus the unfiltered "All" tab, ordered by the mode taxonomy.
// It sits between the search rail and the results, so the lens reads as
// part of the query surface rather than a separate panel.
//
// The tab bar itself is the shared SegmentedTabBar the hover menus use;
// this wrapper only adapts the launcher's chip model (i18n keys, icon
// filenames, live counts) onto it and carries the launcher-only contract:
// empty categories stay in place dimmed and unfocusable so the bar never
// reflows while typing, arrow browsing wraps skipping them, and the bar
// never takes the wheel - off-hour tabs are reached by keyboard focus,
// which nudges the content offset to keep the focused tab visible.
Item {
    id: root

    property var chips: []
    property string selected: ""
    // True while the mode's pool is still streaming (shortcuts): the
    // indicator mark hides until the category set settles.
    property bool tabsLoading: false
    // False while the published counts are a stream's partial tally: every
    // tab's count slot holds a loading ring until the settled publish.
    property bool countsFinal: true
    // Tab-row inset from the rail edges. Writable so the hosting page can
    // flush the first tab against its own edge: the rail chrome's content
    // column already starts at the sidebar, so it overrides this to 0.
    property int railPadding: 12
    signal chipSelected(string id)

    implicitHeight: 24
    height: implicitHeight

    // Chip model adapted to tab entries: labels resolve through Tr here
    // (the taxonomy carries keys), icon filenames resolve against this
    // directory's icon set, and categories without an asset keep an
    // empty icon slot.
    readonly property var _tabs: {
        var list = root.chips || []
        var out = []
        for (var i = 0; i < list.length; i++) {
            var chip = list[i]
            out.push({
                key: chip.id,
                label: Services.Tr.q(String(chip.label)),
                count: chip.count,
                countLoading: !root.countsFinal,
                icon: chip.icon ? Qt.resolvedUrl("icons/" + chip.icon) : ""
            })
        }
        return out
    }

    function chipAt(index) {
        return tabBar.tabAt(index)
    }

    function indexOfChip(id) {
        return tabBar.indexOfKey(id)
    }

    function focusSibling(fromIndex, direction) {
        tabBar.focusSibling(fromIndex, direction)
    }

    function ensureVisible(item) {
        tabBar.ensureVisible(item)
    }

    function activate(index) {
        tabBar.activateTab(index)
    }

    SegmentedTabBar {
        id: tabBar

        anchors.fill: parent
        tabObjectNamePrefix: "launcherCategoryTab"
        model: root._tabs
        selectedKey: root.selected
        dimEmptyTabs: true
        keyboardBrowsing: true
        pressScaleOnPress: true
        labelPixelSize: 12
        leftInset: root.railPadding
        indicatorHeld: root.tabsLoading
        enabled: !root.tabsLoading
        minTabWidth: 68
        onActivated: key => root.chipSelected(key)
    }
}
