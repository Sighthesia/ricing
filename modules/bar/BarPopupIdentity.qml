import QtQuick
import QtQuick.Effects
import "../lazerbar"

// Straight header identity layer with settings rail, optional icon, title and summary.
Rectangle {
    id: root

    property string title
    property string iconSource
    // Monochrome module glyphs opt in to the scheme-aware barIcon tint;
    // colored intents (tray icons) leave this off.
    property bool tintIcon: false
    // Second line under the title. Contract: it carries what the panel BODY does
    // not already show. A widget whose content is the value itself (a slider
    // reading 80%, a card printing 80%) leaves this empty, otherwise the same
    // number appears twice within one small panel - the header says "Brightness
    // 80%" and the slider underneath says "Brightness 80%" again.
    property string summary
    property real hostWidth: 260
    property bool showClose: false
    property bool showPin: false
    property bool pinned: false
    property bool showSidebar: false
    property string sidebarAccessibleName: ""
    // Foreground fade for replacement slides: icon, texts and close fade
    // while the rail background stays opaque.
    property real foregroundOpacity: 1
    // Announce an IN-PLACE change of the two lines. Off by default, because most
    // rails are set once per open and a flash on every repositioned summary would
    // be noise; the mod-key window hint turns both on, because its lines change
    // while the panel sits still - a held modifier plus a tapped key rewrites the
    // title under the user's eyes, and a cut there reads as a glitch.
    //
    // `animatedText` runs the shell's own text transition (`MarqueeLabel`'s scan:
    // the outgoing line falls character by character, the incoming one is revealed
    // left to right) rather than a second transition invented here.
    property bool animatedText: false
    // `changeFlash` washes the rail with the shared click-flash recipe so the
    // change is noticed from the corner of an eye that is not reading the text.
    property bool changeFlash: false
    // Where the change flash's halo is painted, forwarded to ClickFlash. The rail is
    // exactly as tall as the band that clips it, so the halo - which is painted
    // outside its host's box - has no outside of its own to land in; the host passes
    // the popup's overlay, which sits above that clip. See `ClickFlash.haloHost`.
    property Item haloHost: null
    // What the announcement is keyed on: a counter the host bumps once per fired
    // shortcut. Only meaningful together with `animatedText` / `changeFlash`.
    property int announceToken: 0
    signal closeRequested()
    signal pinToggled()
    signal sidebarRequested()

    implicitWidth: hostWidth
    implicitHeight: 48
    width: hostWidth
    height: 48
    color: LazerTheme.settingsRail
    // Clipped like every other surface: the rail's own content must not paint
    // past its box while a line transitions.
    clip: true
    radius: 0

    // The change wash. Declared before the row so it tints the rail UNDER the
    // icon and the two lines: the flash says "something changed here", and a
    // wash over the glyphs would instead read as the text itself flickering.
    //
    // The shared ClickFlash, not a local Rectangle: this event used to paint a
    // bare wash of its own, so a fired shortcut lit the rail but threw no light -
    // the one flash in the shell with no halo - while every other control's click
    // carried both tiers. The colour is `flashWash` (the scheme's own light) and
    // the surface it lands on is the rail, so the halo is pulled toward that
    // tone instead of reading as a white ring floating over it.
    //
    // The halo itself is hosted outside the rail: see `haloHost`. The reach is the
    // shared tier rather than the narrow one the rail used to take, because the
    // light now has somewhere to go - it lands on the body's top rows, and the
    // rail's edge reads as lit instead of as the edge of a cut.
    ClickFlash {
        id: changeFlashSurface
        objectName: "identityChangeFlash"
        anchors.fill: parent
        radius: 0
        color: LazerTheme.flashWash
        surfaceColor: LazerTheme.settingsRail
        glowSpread: 8
        haloHost: root.haloHost
    }

    // Leading accent rule: the popup's one piece of bar language.
    Rectangle {
        id: identitySlash

        x: 7
        anchors.verticalCenter: parent.verticalCenter
        width: 3.5
        height: 22
        radius: 1.75
        antialiasing: true
        opacity: root.foregroundOpacity
        color: LazerTheme.accentColor
        transform: Matrix4x4 {
            matrix: Qt.matrix4x4(
                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * identitySlash.height / 2,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1)
        }

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Left-aligned row: optional 16px icon plus title/summary column.
    Row {
        id: layoutRow
        opacity: root.foregroundOpacity
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 18
        anchors.rightMargin: (root.showClose || root.showPin || root.showSidebar) ? 52 : 12
        spacing: 8

        // Icon slot: 16px glyph plus its optional scheme-aware tint. The
        // wrapper keeps anchored effect children out of the Row — one
        // anchored child makes the whole positioner refuse to lay out,
        // which piled the texts on top of the icon.
        Item {
            id: iconSlot

            width: 16
            height: 16
            anchors.verticalCenter: parent.verticalCenter
            visible: root.iconSource !== ""

            Image {
                id: iconImage
                objectName: "identityIcon"
                anchors.fill: parent
                source: root.iconSource
                asynchronous: true
                fillMode: Image.PreserveAspectFit
            }

            MultiEffect {
                anchors.fill: parent
                source: iconImage
                visible: iconSlot.visible && root.tintIcon
                colorization: 1
                colorizationColor: LazerTheme.barIcon

                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        Column {
            id: textColumn
            width: parent.width - (iconSlot.visible ? iconSlot.width + layoutRow.spacing : 0)
            anchors.verticalCenter: parent.verticalCenter
            spacing: 1

            // `MarqueeLabel` rather than `Text` because it is the shell's single
            // line-of-text contract: it grows with its content up to the cap,
            // scrolls past it instead of eliding, and - the reason it is here -
            // carries `transitionFrom`, the one text transition the shell has.
            // Under reduced motion it degrades to a statically elided line, which
            // is what a `Text` gave before.
            MarqueeLabel {
                id: titleText
                objectName: "identityTitle"
                maxWidth: Math.max(0, Math.round(parent.width))
                text: root.title
                textColor: LazerTheme.textPrimary
                pixelSize: 13
                bold: true
            }

            MarqueeLabel {
                id: summaryText
                objectName: "identitySummary"
                maxWidth: Math.max(0, Math.round(parent.width))
                text: root.summary
                textColor: LazerTheme.textMuted
                pixelSize: 10
                visible: root.summary !== ""
                opacity: visible ? 0.92 : 0
            }
        }
    }

    // The two lines as they were last shown, so a change can be told from an
    // empty edge. `""` on either side is never animated: the rail being filled or
    // emptied is the panel opening or closing, and its own reveal already says so.
    property string _shownTitle: ""
    property string _shownSummary: ""

    // THE TWO EFFECTS ANSWER DIFFERENT QUESTIONS, so they are driven by different
    // things. Trying to run both off one signal is what broke each of them:
    //
    //   * The TRANSITION belongs to the text. It runs when the line's words
    //     change, which is `MarqueeLabel`'s own contract, and it is what makes a
    //     new answer read as replacing an old one rather than as a cut.
    //   * The FLASH belongs to the EVENT. It runs when a shortcut fires, which is
    //     the token. A repeat press of one bind leaves the text identical -
    //     "Workspace 1" twice is still "Workspace 1" - and a rail that stayed
    //     silent would be telling the user the key had stopped working.
    //     `MarqueeLabel` early-returns on identical text, so the flash is the only
    //     thing that can carry that press.
    //
    // The reverse also matters: the overview's title gains its workspace number a
    // frame after the panel opens, when the workspace snapshot lands. That is a
    // text change and NOT an event, so it may transition (it happens under the
    // opening reveal) but it must not flash.
    function _flash() {
        if (!root.changeFlash)
            return
        // Reduced motion and the restart semantics belong to ClickFlash now.
        changeFlashSurface.restart()
    }

    onAnnounceTokenChanged: {
        if (root.announceToken <= 0)
            return
        root._flash()
    }

    onTitleChanged: {
        if (root._shownTitle === root.title)
            return
        const previous = root._shownTitle
        root._shownTitle = root.title
        if (previous === "" || root.title === "") {
            titleText.cancelTransition()
            return
        }
        if (root.animatedText)
            titleText.transitionFrom(previous, root.title)
        else
            // Not a scan change: a takeover by another component. Cancel any
            // sweep a previous animated intent left on this persistent label,
            // or its enter row keeps painting the old title over this one
            // until it retires on its own (~1s) and the right title pops in.
            titleText.cancelTransition()
    }

    onSummaryChanged: {
        if (root._shownSummary === root.summary)
            return
        const previous = root._shownSummary
        root._shownSummary = root.summary
        if (previous === "" || root.summary === "") {
            summaryText.cancelTransition()
            return
        }
        if (root.animatedText)
            summaryText.transitionFrom(previous, root.summary)
        else
            summaryText.cancelTransition()
    }

    // The animatedText binding can land AFTER the title binding in the same
    // currentIntent swap, so the handlers above may still read the previous
    // intent's `true` and start a scan for a face that never asked for one.
    // Leaving the animated regime always cancels, whichever order they land in.
    onAnimatedTextChanged: {
        if (!root.animatedText) {
            titleText.cancelTransition()
            summaryText.cancelTransition()
        }
    }

    // Persistent-menu close affordance pinned to the header's right edge.
    Rectangle {
        id: closeButton
        objectName: "identityCloseButton"
        width: 32
        height: 32
        opacity: root.foregroundOpacity
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        radius: 0
        visible: root.showClose
        enabled: root.showClose
        color: closeHover.hovered ? LazerTheme.hoverFill : "transparent"
        scale: closePress.pressed ? MotionTokens.pressScale : 1
        Behavior on scale {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Text {
            anchors.centerIn: parent
            text: "✕"
            color: closeHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
            font.pixelSize: 14
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Same click flash as every other control: the ✕ is the one affordance in
        // the persistent menu header that closed the panel, and it answered with a
        // hover fill and a press scale but no blink - the confirmation the rest of
        // the shell gives on every accepted activation was missing here.
        ClickFlash {
            id: closeFlash
            anchors.fill: parent
            radius: 0
            surfaceColor: LazerTheme.settingsRail
            glowSpread: 6
        }

        HoverHandler { id: closeHover; blocking: false }
        TapHandler {
            id: closePress
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: {
                closeFlash.restart()
                root.closeRequested()
            }
        }
    }

    // Optional tray pin/unpin affordance on the header's right edge.
    Rectangle {
        id: pinButton
        objectName: "identityPinButton"
        width: 32
        height: 32
        opacity: root.foregroundOpacity
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        radius: 0
        visible: root.showPin && !root.showClose
        enabled: visible
        color: pinHover.hovered
            ? LazerTheme.hoverFill
            : LazerTheme.shade(LazerTheme.hoverFill, 0)
        scale: pinPress.pressed ? MotionTokens.pressScale : 1
        Behavior on scale {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        BarIcon {
            anchors.centerIn: parent
            width: 14
            height: 14
            source: Qt.resolvedUrl("../lazerbar/icons/pin.svg")
            tint: root.pinned
                ? LazerTheme.accentColor
                : (pinHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted)
        }

        ClickFlash {
            id: pinFlash
            anchors.fill: parent
            radius: 0
            surfaceColor: LazerTheme.settingsRail
            glowSpread: LazerTheme.glowReachNarrow
        }

        HoverHandler { id: pinHover; blocking: false }
        TapHandler {
            id: pinPress
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: {
                pinFlash.restart()
                root.pinToggled()
            }
        }
    }

    // Optional open-in-sidebar affordance pinned to the header's right edge.
    Rectangle {
        id: sidebarButton
        objectName: "identitySidebarButton"
        width: 32
        height: 32
        opacity: root.foregroundOpacity
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        radius: 0
        visible: root.showSidebar && !root.showClose && !root.showPin
        enabled: visible
        Accessible.role: Accessible.Button
        Accessible.name: root.sidebarAccessibleName
        color: sidebarHover.hovered
            ? LazerTheme.hoverFill
            : LazerTheme.shade(LazerTheme.hoverFill, 0)
        scale: sidebarPress.pressed ? MotionTokens.pressScale : 1
        Behavior on scale {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        BarIcon {
            anchors.centerIn: parent
            width: 14
            height: 14
            source: Qt.resolvedUrl("../lazerbar/icons/sidebar-right.svg")
            tint: sidebarHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
        }

        ClickFlash {
            id: sidebarFlash
            anchors.fill: parent
            radius: 0
            surfaceColor: LazerTheme.settingsRail
            glowSpread: LazerTheme.glowReachNarrow
        }

        HoverHandler { id: sidebarHover; blocking: false }
        TapHandler {
            id: sidebarPress
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: {
                sidebarFlash.restart()
                root.sidebarRequested()
            }
        }
    }
}
