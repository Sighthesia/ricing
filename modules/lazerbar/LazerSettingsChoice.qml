import QtQuick
import QtQuick.Effects

// Offer documented enum values through a compact embedded-label dropdown.
Item {
    id: root

    property var model: []
    property string currentValue: ""
    property bool enabled: true
    property bool rowEnabled: true
    property real availableWidth: Infinity
    property real requestedWidth: implicitWidth
    property string accessibleName: ""
    property string fieldLabel: ""
    property bool fillWidth: true
    readonly property string rowPresentation: "choice"
    readonly property bool effectiveEnabled: enabled && rowEnabled
    readonly property real effectiveAvailableWidth: isFinite(Number(availableWidth)) ? Math.max(0, Number(availableWidth)) : Infinity
    readonly property string displayLabel: labelFor(currentValue)
    // Pointer-acquired focus must not paint the keyboard ring; Tab focus does.
    property bool pointerFocus: false
    readonly property bool focusVisible: activeFocus && !pointerFocus
    readonly property bool hovered: headerHover.hovered
    property bool menuOpen: false
    readonly property real optionListHeight: menuOpen && effectiveEnabled && model.length > 0
        ? Math.min(LazerTheme.dropdownMaxHeight, model.length * 30 + 18) : 0
    readonly property real menuReservedHeight: optionListHeight
    readonly property real mainControlHeight: LazerTheme.settingsChoiceHeight
    readonly property Item headerItem: headerSurface
    readonly property Item surfaceItem: headerSurface
    readonly property bool flashActive: headerFlash.flashActive
    readonly property Item flashOverlayItem: headerFlash.flashOverlayItem
    readonly property Animation flashAnimationItem: headerFlash.flashAnimationItem
    readonly property alias chevronItem: chevron
    property int preselectIndex: -1
    signal valueSelected(string value)

    implicitWidth: 190
    implicitHeight: LazerTheme.settingsChoiceHeight + (optionListHeight > 0 ? 5 + optionListHeight + 9 : 0)
    width: Math.min(Math.max(0, isFinite(Number(requestedWidth)) ? Number(requestedWidth) : implicitWidth), effectiveAvailableWidth)
    height: implicitHeight
    activeFocusOnTab: effectiveEnabled
    opacity: effectiveEnabled ? 1 : LazerTheme.settingsDisabledAlpha
    Accessible.role: Accessible.ComboBox
    Accessible.name: accessibleName

    function validValue(candidate) {
        for (var i = 0; i < model.length; i++)
            if (String(model[i].value) === String(candidate))
                return true
        return false
    }

    function labelFor(candidate) {
        for (var i = 0; i < model.length; i++)
            if (String(model[i].value) === String(candidate))
                return String(model[i].label)
        return ""
    }

    function selectValue(candidate) {
        if (!effectiveEnabled || !validValue(candidate))
            return
        var changed = String(candidate) !== currentValue
        if (changed) {
            valueSelected(String(candidate))
            root.restartHeaderFlash()
            var option = optionList.itemAtIndex(root.indexOfValue(candidate))
            if (option && option.restartFlash)
                option.restartFlash()
        }
        root.closeMenu()
    }

    // Programmatic cycling helper; keyboard and pointer no longer cycle values.
    function selectNext(delta) {
        var index = -1
        for (var i = 0; i < model.length; i++)
            if (String(model[i].value) === currentValue) index = i
        if (index < 0 || model.length === 0) return
        selectValue(model[(index + delta + model.length) % model.length].value)
    }

    function openMenu() {
        if (!root.effectiveEnabled || model.length === 0)
            return
        if (root.menuOpen) {
            root.restartHeaderFlash()
            root.closeMenu()
            return
        }
        root.menuOpen = true
        root.preselectIndex = Math.max(0, indexOfValue(root.currentValue))
        root.restartHeaderFlash()
    }

    function restartHeaderFlash() {
        if (root.effectiveEnabled)
            headerFlash.restart()
    }

    function closeMenu() {
        if (!root.menuOpen)
            return
        root.menuOpen = false
        root.preselectIndex = -1
    }

    function focusHeader() {
        if (root.effectiveEnabled)
            root.forceActiveFocus()
    }

    function indexOfValue(candidate) {
        for (var i = 0; i < model.length; i++)
            if (String(model[i].value) === String(candidate))
                return i
        return -1
    }

    function selectPreselected() {
        if (preselectIndex >= 0 && preselectIndex < model.length)
            selectValue(model[preselectIndex].value)
    }

    function movePreselect(delta) {
        if (!menuOpen || model.length === 0)
            return
        preselectIndex = Math.max(0, Math.min(model.length - 1,
            (preselectIndex < 0 ? 0 : preselectIndex) + delta))
    }

    Keys.onPressed: event => {
        if (!root.effectiveEnabled)
            return
        root.pointerFocus = false
        if (root.menuOpen && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
            root.selectPreselected()
            event.accepted = true
        } else if (root.menuOpen && event.key === Qt.Key_Escape) {
            root.closeMenu()
            event.accepted = true
        } else if (root.menuOpen && event.key === Qt.Key_Up) {
            root.movePreselect(-1)
            event.accepted = true
        } else if (root.menuOpen && event.key === Qt.Key_Down) {
            root.movePreselect(1)
            event.accepted = true
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space
                || (event.key === Qt.Key_Down && (event.modifiers & Qt.AltModifier))) {
            root.openMenu()
            event.accepted = true
        }
    }

    onEffectiveEnabledChanged: {
        if (!effectiveEnabled) {
            if (activeFocus)
                focus = false
            if (menuOpen)
                root.closeMenu()
        }
    }

    // Clearing focus also clears the pointer origin, so the next Tab entrance
    // gets the keyboard ring again.
    onActiveFocusChanged: {
        if (!activeFocus)
            pointerFocus = false
    }

    onVisibleChanged: {
        if (!visible && menuOpen)
            root.closeMenu()
    }

    // Keep the field label and selected value inside one compact surface.
    Rectangle {
        id: headerSurface
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: LazerTheme.settingsChoiceHeight
        radius: LazerTheme.settingsControlRadius
        color: headerHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsControlSurface
        // Only an open menu owns an edge; hover is the fill lift above.
        border.width: root.menuOpen ? 2 : 0
        border.color: LazerTheme.settingsAccent
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }

        // Confirm opening or committing the choice without owning input.
        ClickFlash {
            id: headerFlash
            z: 1
            anchors.fill: parent
            radius: parent.radius
        }

        // Keep the field label and selected value inside the title surface,
        // on the row content padding so choice text aligns with the inline
        // and split rows' label column instead of sitting 3px left of it.
        Column {
            id: fieldColumn
            anchors.left: parent.left
            anchors.leftMargin: LazerTheme.settingsRowContentPadding
            anchors.right: chevron.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            Text {
                width: parent.width
                text: root.fieldLabel
                color: LazerTheme.settingsNavInactive
                elide: Text.ElideRight
                font.pixelSize: 11
            }

            Text {
                width: parent.width
                text: root.displayLabel
                color: LazerTheme.textPrimary
                elide: Text.ElideRight
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
        }

        // Show the downward chevron on the header's right edge.
        Image {
            id: chevron
            anchors.right: parent.right
            anchors.rightMargin: LazerTheme.settingsRowContentPadding
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            source: root.menuOpen ? "icons/chevron-up.svg" : "icons/chevron-down.svg"
            fillMode: Image.PreserveAspectFit
        }
        MultiEffect {
            anchors.fill: chevron
            source: chevron
            visible: chevron.visible
            colorization: 1
            colorizationColor: LazerTheme.settingsNavInactive
        }
    }

    // Keyboard focus ring, kept outside the header so it never changes the
    // header's hit box or the row metrics. The open edge already marks the
    // menu, so the ring yields to it.
    Rectangle {
        z: 3
        anchors.fill: headerSurface
        anchors.margins: -2
        radius: headerSurface.radius + 2
        color: "transparent"
        border.width: 1.5
        border.color: LazerTheme.focusRing
        visible: root.effectiveEnabled && root.focusVisible && !root.menuOpen
        opacity: visible ? 1 : 0
        enabled: false
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }

    // Keep the expanded options inside the Choice layout tree.
    Rectangle {
        id: optionSurface
        anchors.left: parent.left
        anchors.right: parent.right
        y: LazerTheme.settingsChoiceHeight + 5
        height: optionListHeight
        radius: LazerTheme.settingsControlRadius
        color: LazerTheme.settingsMenuBackground
        border.width: root.menuOpen ? 2 : 0
        border.color: LazerTheme.settingsAccent
        visible: optionListHeight > 0
        clip: true

        HoverHandler { id: optionSurfaceHover; enabled: optionListHeight > 0 }

        // Scroll only the option list when the model exceeds the menu cap.
        ListView {
            id: optionList
            anchors.fill: parent
            anchors.margins: 9
            clip: true
            // Keep the selected label independent of the popup delegates.
            model: root.menuOpen ? root.model : null
            interactive: root.model.length > 6
            boundsBehavior: Flickable.StopAtBounds

            // Paint one selectable option inside the expanded Choice.
            delegate: Rectangle {
                width: optionList.width
                height: 30
                radius: 5
                color: String(modelData.value) === root.currentValue ? LazerTheme.settingsAccent
                       : (optionHover.hovered || index === root.preselectIndex
                          ? LazerTheme.settingsMenuHover : "transparent")
                Behavior on color { ColorAnimation { duration: MotionTokens.dropdownItem } }

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 15
                    anchors.right: parent.right
                    anchors.rightMargin: 15
                    anchors.verticalCenter: parent.verticalCenter
                    text: modelData.label
                    color: LazerTheme.textPrimary
                    font.pixelSize: 14
                    font.weight: String(modelData.value) === root.currentValue ? Font.DemiBold : Font.Normal
                    elide: Text.ElideRight
                }

                HoverHandler {
                    id: optionHover
                    onHoveredChanged: {
                        if (optionHover.hovered)
                            root.preselectIndex = index
                    }
                }
                TapHandler {
                    onTapped: root.selectValue(String(modelData.value))
                }

                Rectangle {
                    id: optionFlashOverlay
                    z: 1
                    anchors.fill: parent
                    radius: parent.radius
                    color: LazerTheme.textPrimary
                    opacity: 0
                    enabled: false
                }

                NumberAnimation {
                    id: optionFlashAnimation
                    target: optionFlashOverlay
                    property: "opacity"
                    from: MotionTokens.clickFlashOpacity
                    to: 0
                    duration: MotionTokens.clickFlashDuration
                    easing.type: MotionTokens.clickFlashEasing
                    running: false
                }

                function restartFlash() {
                    if (MotionTokens.reducedMotion) {
                        optionFlashAnimation.stop()
                        optionFlashOverlay.opacity = 0
                        return
                    }
                    optionFlashAnimation.restart()
                }

                Connections {
                    target: MotionTokens
                    function onReducedMotionChanged() {
                        if (MotionTokens.reducedMotion)
                            restartFlash()
                    }
                }
            }
        }
    }

    // Keep hover state local to the dropdown header so the parent row can
    // observe it without changing the header's input boundary.
    HoverHandler {
        id: headerHover
        enabled: root.effectiveEnabled
    }
    TapHandler {
        enabled: root.effectiveEnabled
        onTapped: {
            root.pointerFocus = true
            root.forceActiveFocus()
            root.openMenu()
        }
    }

    readonly property Item fieldColumnItem: fieldColumn
}
