import QtQuick

// Password sibling of LazerSettingsTextField: the same outlined surface,
// focus ring and placeholder fade, with the osu capsule-mask editor inside
// instead of plain glyphs. Text syncs live both ways (hosts enable their
// submit action from it, unlike the text field's commit-on-blur contract);
// Enter emits submitted() rather than committing.
FocusScope {
    id: root

    property string text: ""
    property string placeholderText: ""
    property bool enabled: true
    property bool rowEnabled: true
    property real availableWidth: Infinity
    property real requestedWidth: implicitWidth
    property string accessibleName: ""
    property bool fillWidth: true
    readonly property bool effectiveEnabled: enabled && rowEnabled
    readonly property real effectiveAvailableWidth: isFinite(Number(availableWidth)) ? Math.max(0, Number(availableWidth)) : Infinity
    readonly property bool focusVisible: editor.activeFocus
    readonly property bool hovered: fieldHover.hovered
    readonly property Item editorItem: editor
    readonly property Item surfaceItem: fieldSurface
    property bool syncingEditor: false
    signal submitted()

    implicitWidth: 240
    implicitHeight: 38
    width: Math.min(Math.max(0, isFinite(Number(requestedWidth)) ? Number(requestedWidth) : implicitWidth), effectiveAvailableWidth)
    height: implicitHeight
    Behavior on width { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint } }
    opacity: effectiveEnabled ? 1 : LazerTheme.settingsDisabledAlpha
    activeFocusOnTab: effectiveEnabled
    Accessible.role: Accessible.EditableText
    Accessible.name: accessibleName

    function focusEditor() {
        if (effectiveEnabled)
            editor.forceActiveFocus()
    }

    function syncEditorFromText() {
        if (syncingEditor || editor.text === root.text)
            return
        syncingEditor = true
        editor.text = root.text
        syncingEditor = false
    }

    // External writes (form reset, host clear) land in the editor; editor
    // edits update text from the editor's own handler below.
    onTextChanged: syncEditorFromText()
    Component.onCompleted: syncEditorFromText()

    onActiveFocusChanged: {
        if (activeFocus && effectiveEnabled && !editor.activeFocus)
            editor.forceActiveFocus()
    }

    onEffectiveEnabledChanged: {
        if (!effectiveEnabled) {
            if (editor.activeFocus)
                editor.focus = false
            if (activeFocus)
                focus = false
        }
    }

    // The shared settings-control surface, identical to the text field's:
    // always drawn at rest, intensified (2px accent) on keyboard focus.
    Rectangle {
        id: fieldSurface
        x: 0
        width: parent.width
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        radius: LazerTheme.settingsControlRadius
        color: LazerTheme.settingsControlSurface
        border.width: editor.activeFocus ? 2 : 1
        border.color: editor.activeFocus ? LazerTheme.settingsAccent : LazerTheme.divider
        Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Capsule-mask editor; the field surface insets the text by the shared
    // control padding so glyphs never hug either border.
    OsuPasswordField {
        id: editor
        anchors.left: parent.left
        anchors.leftMargin: LazerTheme.settingsControlPadding
        anchors.right: parent.right
        anchors.rightMargin: LazerTheme.settingsControlPadding
        anchors.verticalCenter: parent.verticalCenter
        clip: true
        enabled: root.effectiveEnabled
        caretColor: LazerTheme.textPrimary
        font.weight: Font.DemiBold
        onTextChanged: {
            if (!root.syncingEditor && root.text !== text)
                root.text = text
        }
        Keys.onReturnPressed: root.submitted()
        Keys.onEnterPressed: root.submitted()
    }

    // Placeholder fades rather than cutting, mirroring the text field.
    Text {
        id: placeholder
        anchors.left: editor.left
        anchors.verticalCenter: editor.verticalCenter
        readonly property bool shouldShow: !editor.text && !editor.activeFocus
        visible: opacity > 0
        opacity: shouldShow ? 1 : 0
        text: root.placeholderText
        color: LazerTheme.textMuted
        font.pixelSize: 14

        Behavior on opacity {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.placeholderFade; easing.type: Easing.OutQuad }
        }
    }

    // Keep hover state local to the editable surface, as in the text field.
    HoverHandler {
        id: fieldHover
        enabled: root.effectiveEnabled
    }
    TapHandler {
        enabled: root.effectiveEnabled
        onTapped: editor.forceActiveFocus()
    }
}
