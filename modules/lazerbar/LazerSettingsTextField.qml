import QtQuick

// Keep text editing isolated from persistence and own keyboard focus reliably.
// Uses osu's outlined surface and commits on Enter or focus loss, deduplicated
// against the last committed text so focus changes do not double-save.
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
    // Settings-row hosts extend the surface 6px past the field's left edge
    // (text stays flush with the row content edge); direct hosts that sit
    // flush in a column turn this off so the surface aligns with siblings.
    property bool ringExtendsLeft: true
    // Stack below a slider-style small label: full-width editor, left aligned.
    readonly property bool smallRowLabel: true
    readonly property bool effectiveEnabled: enabled && rowEnabled
    readonly property real effectiveAvailableWidth: isFinite(Number(availableWidth)) ? Math.max(0, Number(availableWidth)) : Infinity
    readonly property string displayText: text
    readonly property bool focusVisible: editor.activeFocus
    readonly property bool hovered: fieldHover.hovered
    readonly property Item editorItem: editor
    readonly property Item surfaceItem: fieldSurface
    property bool syncingEditor: false
    property bool pendingExternalText: false
    property bool committing: false
    property string lastCommittedText: ""
    signal textCommitted(string text)
    signal clearRequested()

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
        editor.suppressDeleteFx = true
        editor.text = root.text
        editor.suppressDeleteFx = false
        syncingEditor = false
    }

    onTextChanged: {
        if (editor.activeFocus && !committing) {
            pendingExternalText = true
            return
        }
        pendingExternalText = false
        syncEditorFromText()
    }
    Component.onCompleted: {
        syncEditorFromText()
        lastCommittedText = editor.text.trim()
    }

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
            if (pendingExternalText) {
                pendingExternalText = false
                syncEditorFromText()
            }
        }
    }

    onFocusChanged: {
        if (!focus && pendingExternalText) {
            pendingExternalText = false
            syncEditorFromText()
        }
    }

    function commit() {
        if (!root.effectiveEnabled)
            return
        var trimmed = editor.text.trim()
        if (trimmed === root.lastCommittedText)
            return
        committing = true
        root.lastCommittedText = trimmed
        textCommitted(trimmed)
        committing = false
        pendingExternalText = false
        syncEditorFromText()
    }

    function clear() {
        if (!root.effectiveEnabled)
            return
        clearRequested()
    }

    // Provide the outlined field surface and focus ring. The surface is
    // always drawn (control fill + hairline border) so focusing only
    // intensifies it; an invisible-at-rest ring popped in on click and
    // read as the box suddenly growing. Hover feedback still lives on
    // the row card, so the ring itself tracks keyboard focus only.
    // The surface extends 6px past the field's left edge while the text
    // stays flush with it: the text left edge aligns with slider values
    // on the row content edge, the ring clears the glyphs by 6px, and it
    // still sits 6px inside the card edge instead of merging into it.
    Rectangle {
        id: fieldSurface
        x: root.ringExtendsLeft ? -6 : 0
        width: parent.width + (root.ringExtendsLeft ? 6 : 0)
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        radius: LazerTheme.settingsControlRadius
        color: LazerTheme.settingsControlSurface
        border.width: editor.activeFocus ? 2 : 1
        border.color: editor.activeFocus ? LazerTheme.settingsAccent : LazerTheme.divider
        Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // OsuTextField keeps native editing behaviour and adds the smooth osu
    // caret plus falling-ghost feedback for deleted characters. The text
    // stays flush with the field edge so it aligns with slider values on
    // the row content edge; the surface ring (shifted 12px left) provides
    // the breathing room instead. The placeholder follows the same edge.
    OsuTextField {
        id: editor
        anchors.left: parent.left
        anchors.leftMargin: root.ringExtendsLeft ? 0 : 6
        anchors.right: parent.right
        anchors.rightMargin: 0
        anchors.verticalCenter: parent.verticalCenter
        clip: true
        enabled: root.effectiveEnabled
        color: LazerTheme.textPrimary
        selectionColor: LazerTheme.osuPink
        font.pixelSize: 14
        font.weight: Font.DemiBold
        horizontalAlignment: TextInput.AlignLeft
        onAccepted: root.commit()
        onActiveFocusChanged: {
            if (!activeFocus) {
                if (root.pendingExternalText) {
                    root.pendingExternalText = false
                    root.syncEditorFromText()
                }
                root.commit()
            }
        }
    }

    // Placeholder fades rather than cutting: osu's FadingPlaceholderText is
    // Show() = FadeIn(200) / Hide() = FadeOut(200). opacity carries the state;
    // visible only drops the glyph once the fade-out has landed.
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

    // Keep hover state local to the editable surface so its parent row can
    // observe it without changing the text field's input boundary.
    HoverHandler {
        id: fieldHover
        enabled: root.effectiveEnabled
    }
    TapHandler {
        enabled: root.effectiveEnabled
        onTapped: {
            editor.forceActiveFocus()
        }
    }
}
