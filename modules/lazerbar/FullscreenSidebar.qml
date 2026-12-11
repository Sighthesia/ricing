import QtQuick
import "../../services" as Services

// Own the launcher navigation rail using the shared rail chrome:
// collapsible width, icon nav items, one shared accent indicator moved
// between entries, and a bottom collapse toggle. This host only
// supplies its entry list and selection identity.
Item {
    id: root

    property var entries: []
    property string selected: ""
    property bool expanded: true
    // Collapse progress, 0 = contracted, 1 = expanded. The host animates this
    // (WaveSurfaceHost drives it off the settings panel's own curve) so the rail
    // and its insets move on ONE curve. A host that writes only `expanded`
    // still gets a correct rail, just without the transition.
    property real expansionProgress: expanded ? 1 : 0
    signal selectedChangedByUser(string value)
    signal collapseToggled()

    // Rail geometry mirrors the settings sidebar: padded column of 46px items.
    readonly property int railTop: 12
    readonly property bool showLabels: expanded && width >= 130
    property alias selectionIndicatorItem: rail.selectionIndicator

    // ONE column of peer entries. The three mode filters and the control-center
    // view are the same KIND of thing to the user - each one changes what this
    // page's content area shows - so they share a single list, a single accent
    // indicator and a single row arithmetic. Nothing here partitions by entry
    // kind: a `section` field, if a caller ever adds one, is data the rail does
    // not read, because a second band would be a second layout for a difference
    // the content area already shows.
    function selectedIndex() {
        for (var i = 0; i < entries.length; i++)
            if (entries[i].id === selected)
                return i
        return -1
    }

    // Shared rail surface, wake, item column and bottom toggle.
    LazerRailSidebar {
        id: rail
        anchors.fill: parent
        expanded: root.expanded
        expansionProgress: root.expansionProgress
        selectedIndex: root.selectedIndex()
        selectionKey: root.selected
        selectionValid: root.selectedIndex() >= 0
        selectionVisible: root.selectedIndex() >= 0
        contentTop: root.railTop

        Repeater {
            model: root.entries

            delegate: LazerSettingsNavItem {
                required property var modelData
                required property int index
                width: parent.width
                label: modelData.label
                iconSource: modelData.icon || ""
                expanded: root.expanded
                expansionProgress: root.expansionProgress
                selected: root.selected === modelData.id
                sharedSelectionIndicator: root.selectionIndicatorItem
                onActivated: root.selectedChangedByUser(modelData.id)
            }
        }

        // Bottom collapse toggle: the shared rail control, at the same
        // 40px height, full-width slot, 12px surface radius and 20px icon.
        bottomActions: RailActionButton {
            width: root.width
            height: 40
            accessibleName: root.expanded ? Services.Tr.q("settings.collapseSidebar") : Services.Tr.q("settings.expandSidebar")
            iconSource: root.expanded ? "icons/chevron-left.svg" : "icons/chevron-right.svg"
            onActivated: root.collapseToggled()
        }
    }
}
