import QtQuick
import "../lazerbar"
import "../../services/volume/VolumeLogic.js" as VolumeLogic
import "../../services" as Services

// One direction of the audio device picker: a section header over the list of
// device rows, the current one carrying a left accent band. Shared by the
// output and the input section so the two cannot drift apart.
//
// Two things here exist because of what the real device names look like, not
// because of taste:
//
//   - Rows carry no glyph: the section title already says which direction the
//     list is, and a repeated icon on every row said the same thing three times.
//   - A list whose names share a leading run ("Ryzen HD Audio Controller ...")
//     hoists that run into the header once. On a three-microphone machine the
//     shared prefix pushed "Speaker" / "Microphone" / "Digital" - the only words
//     that tell the rows apart - past the end of every row.
//
// This section does not scroll on its own: the popup's one Flickable owns the
// scroll for the whole body, so every row is rendered and the page moves as a
// single surface. A single-device section folds to its title row on its own,
// which is the common case on a laptop and keeps that case from spending a
// full row on a choice that has only one answer.
Item {
    id: root

    property string sectionTitle: ""
    property var devices: []
    property var currentDevice: null
    property bool isInput: false
    property string emptyText: Services.Tr.q("popup.audio.noDevices")
    property bool sectionVisible: true
    signal deviceActivated(var device)

    readonly property int rowHeight: 38
    readonly property int rowGap: 4
    // 10px inset, no glyph column.
    readonly property int cardPadding: 10
    // Room the header's trailing rule keeps for itself, so the hoisted scope text
    // can size itself without measuring the rule (which is positioned after it).
    readonly property int ruleReserve: 36
    readonly property int chevronSize: 10

    readonly property int listContentHeight: root.devices && root.devices.length > 0
        ? root.devices.length * root.rowHeight + (root.devices.length - 1) * root.rowGap
        : 0
    // The empty line is a sibling of the list, not of it, so a section with no
    // devices still reads as a section rather than collapsing to a bare title.
    readonly property int emptyLineHeight: root.sectionVisible && root.listContentHeight === 0 ? 18 : 0

    // One device is not a choice: fold the section to its title row. The
    // binding is the default; the header tap below breaks it, and a change in
    // the foldable state restores that default.
    readonly property bool foldable: root.devices !== null && root.devices !== undefined
        && root.devices.length === 1
    property bool _folded: root.foldable
    onFoldableChanged: root._folded = root.foldable
    readonly property bool collapsed: root.foldable && root._folded

    implicitWidth: 300
    implicitHeight: root.sectionVisible
        ? sectionHeader.height + (root.collapsed ? 0 : (root.listContentHeight > 0
            ? sectionHeader.gap + root.listContentHeight
            : (root.emptyLineHeight > 0 ? sectionHeader.gap + root.emptyLineHeight : 0)))
        : 0
    height: implicitHeight
    visible: root.sectionVisible

    // Full labels first, then the shared run, because the prefix can only be
    // computed from the labels as written.
    readonly property var labels: {
        if (!root.devices)
            return []
        var out = []
        for (var i = 0; i < root.devices.length; i += 1)
            out.push(root.deviceName(root.devices[i]))
        return out
    }
    readonly property string sharedPrefix: VolumeLogic.sharedLabelPrefix(root.labels)

    // Small muted header plus a thin rule. A title on its own would not read as a
    // group at this density; the rule is what separates one block from the next,
    // and it follows the panel's "structure by brightness and thin bands" rule
    // instead of boxing the section in a rounded container.
    Item {
        id: sectionHeader
        objectName: root.sectionTitle + "Header"
        width: parent.width
        height: 16
        readonly property int gap: 6

        // Laid out by hand, not with a Row. Two things make a Row wrong here and
        // both showed up as a `QQuickItem::polish() loop` on every open:
        //
        //   - A positioner writes its children's `y`, so an `anchors.verticalCenter`
        //     on the same children fights it for the same property whenever the
        //     children are not all the same height.
        //   - The scope text measured its own width against the Row's width, and
        //     the Row's width is the sum of its children's widths - so
        //     row.width -> scope.width -> row.width, forever.
        //
        // Each item below depends only on the item before it and on the header's
        // own width, which is what makes the chain terminate.

        // Small 14-degree section slash echoing the top bar's S1 language.
        Rectangle {
            id: sectionSlash
            x: 2
            y: Math.round((sectionHeader.height - height) / 2)
            width: 2.5
            height: 11
            radius: 1.25
            antialiasing: true
            color: LazerTheme.accentColor
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * sectionSlash.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }
        }

        // The title is the only thing naming the direction.
        Text {
            id: sectionTitle
            objectName: "audioSectionTitle"
            x: 10
            y: Math.round((sectionHeader.height - height) / 2)
            // The title may claim at most 40% of the row, so a long title elides
            // instead of pushing the scope and the rule off the end.
            width: Math.max(0, Math.min(implicitWidth, sectionHeader.width * 0.4))
            text: root.sectionTitle
            color: LazerTheme.settingsNavInactive
            font.pixelSize: 11
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        // The hoisted hardware prefix, stated once instead of on every row. A
        // folded section names the one device it holds instead: the prefix is
        // empty for a single label, and an empty scope would leave the only
        // controllable thing in the section unnamed.
        Text {
            id: sectionScope
            objectName: "audioSectionScope"
            x: sectionTitle.x + sectionTitle.width + 6
            y: Math.round((sectionHeader.height - height) / 2)
            // Bounded against CONSTANTS, not against the rule's own width. The
            // rule's width depends on its x, which depends on this width - so
            // measuring against it would close the loop all over again.
            width: Math.max(0, Math.min(implicitWidth,
                sectionHeader.width - x - root.ruleReserve
                - (root.foldable ? root.chevronSize + 6 : 0)))
            visible: width > 0
            text: root.collapsed
                ? (root.labels.length > 0 ? String(root.labels[0]) : "")
                : root.sharedPrefix
            color: root.collapsed ? LazerTheme.textPrimary : LazerTheme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
        }

        // Thin rule out to the right edge.
        Rectangle {
            id: sectionRule
            objectName: "audioSectionRule"
            x: sectionScope.visible ? sectionScope.x + sectionScope.width + 8
                                    : sectionTitle.x + sectionTitle.width + 8
            y: Math.round((sectionHeader.height - height) / 2)
            width: Math.max(0, sectionHeader.width - x)
            height: 1
            color: LazerTheme.divider
            opacity: 0.7
        }

        // Fold affordance, only when there is something to fold. It sits past
        // the rule's reserve so the scope never has to measure it.
        BarIcon {
            objectName: "audioSectionChevron"
            x: sectionHeader.width - width
            y: Math.round((sectionHeader.height - height) / 2)
            width: root.chevronSize
            height: root.chevronSize
            visible: root.foldable
            source: root.collapsed ? "../lazerbar/icons/chevron-right.svg"
                                   : "../lazerbar/icons/chevron-down.svg"
            tint: LazerTheme.textMuted
        }

        TapHandler {
            objectName: "audioSectionFoldTap"
            enabled: root.foldable
            onTapped: root._folded = !root._folded
        }
    }

    // Empty-state line: a claim about the device list, not about a scan, since
    // this list is read from a live graph rather than searched for.
    Text {
        id: emptyLabel
        objectName: "audioDeviceEmptyText"
        width: parent.width
        height: root.emptyLineHeight
        visible: root.emptyLineHeight > 0
        y: sectionHeader.height + sectionHeader.gap
        verticalAlignment: Text.AlignVCenter
        text: root.emptyText
        color: LazerTheme.textMuted
        font.pixelSize: 11
        elide: Text.ElideRight
    }

    // Every row, laid into the popup's one scrolling column.
    Column {
        id: deviceRows
        // Scoped by section so the two instances are addressable apart: the
        // output and input pickers are the same component, and a shared
        // objectName left only the first one findable by tests and probes.
        objectName: root.sectionTitle + "DeviceListView"
        width: parent.width
        height: root.collapsed ? 0 : root.listContentHeight
        visible: !root.collapsed && root.listContentHeight > 0
        y: sectionHeader.height + sectionHeader.gap
        spacing: root.rowGap

        Repeater {
            model: root.devices || []

            delegate: LazerSelectableRow {
                id: deviceRow

                required property var modelData
                required property int index

                // A device unplugged while the panel is open hands this delegate
                // an undefined role for a frame; every derived read is gated so
                // that frame paints an empty card instead of logging a warning
                // per field.
                readonly property bool valid: deviceRow.modelData !== undefined && deviceRow.modelData !== null
                readonly property bool muted: deviceRow.valid && deviceRow.modelData.audio
                    && deviceRow.modelData.audio.muted === true

                objectName: "audioDeviceRow" + deviceRow.index
                width: root.width
                height: root.rowHeight
                // The selected row is a brightness step plus the accent band,
                // not an accent-coloured fill: a saturated card would out-shout
                // the master row it sits under.
                selected: deviceRow.valid
                    && root.currentDevice !== null
                    && root.currentDevice !== undefined
                    && deviceRow.modelData.id === root.currentDevice.id
                labelText: deviceRow.valid
                    ? VolumeLogic.trimLabelPrefix(root.deviceName(deviceRow.modelData), root.sharedPrefix)
                    : ""
                nameObjectName: "audioDeviceName"
                // One state word per row. "Current" says the device is the one
                // in use; a muted device says so instead of a level that would
                // still claim an input. Only an input keeps a live level, since
                // that is the one number an output row cannot show.
                stateText: {
                    if (!deviceRow.valid)
                        return ""
                    if (deviceRow.selected)
                        return Services.Tr.q("popup.audio.current")
                    if (deviceRow.muted)
                        return Services.Tr.q("popup.audio.muted")
                    if (root.isInput)
                        return root.deviceLevelLabel(deviceRow.modelData)
                    return ""
                }
                stateObjectName: "audioDeviceLevel"
                stateColor: deviceRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                selectedBarObjectName: "audioDeviceSelectedBar"
                onActivated: {
                    if (deviceRow.valid)
                        root.deviceActivated(deviceRow.modelData)
                }
            }
        }
    }

    // Label for a device node, with the same description-first preference the
    // service uses so the mixer and the device list never name a device
    // differently.
    function deviceName(device) {
        if (!device)
            return ""
        var desc = device.description == null ? "" : String(device.description).trim()
        if (desc !== "")
            return desc
        return device.name == null ? "" : String(device.name)
    }

    function deviceLevelLabel(device) {
        if (!device || !device.audio)
            return ""
        return root.levelFormatter(device)
    }

    // Injected so the popup keeps this file free of service imports and builds
    // its labels from its inputs alone.
    property var levelFormatter: function (device) {
        if (device.audio.muted === true)
            return Services.Tr.q("popup.audio.muted")
        var raw = Number(device.audio.volume)
        if (!isFinite(raw))
            return ""
        return Math.round(Math.max(0, Math.min(1, raw)) * 100) + "%"
    }
}
