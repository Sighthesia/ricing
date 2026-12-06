import QtQuick
import Quickshell
import Quickshell.Wayland
import "../lazerbar"
import "../../services" as Services
import "./BarHoverLogic.js" as BarHoverLogic
import "./BarPopupMotion.js" as BarPopupMotion

// Per-screen fixed hover popup host with stable PanelWindow geometry.
// Keeps the layer-shell window size fixed; only the inner TwoLayerPopup
// animates via revealProgress. Hover bridge lives in open/close timers.
PanelWindow {
    id: root

    // Name the surface so compositor diagnostics can identify it.
    WlrLayershell.namespace: "afloat-popup"
    // Keep the full-screen owner below the bar and settings owners.
    // The mask limits input to the small active popup rectangle.
    WlrLayershell.layer: WlrLayer.Top
    // Take keyboard only while a text field inside the popup is open (the
    // Wi-Fi password row); otherwise typing stays free for the rest of the session.
    // The guard is load-bearing: the body loader mounts after this window, so
    // `popupActions` is null on the binding's first evaluation and an unguarded
    // read throws — Qt then drops the binding for the whole session and the
    // surface stays keyboardFocus: None forever (measured: the unguarded
    // binding produced exactly that TypeError at startup and niri reported
    // keyboard_interactivity None while the password row was open).
    WlrLayershell.keyboardFocus: popupActions && popupActions.wantsKeyboard
            ? WlrKeyboardFocus.Exclusive : WlrKeyboardFocus.None

    // Intent payload from the hovered widget.
    property var intent: null
    property var currentIntent: null
    property var pendingIntent: null
    property int transitionSerial: 0
    readonly property bool closeTimerRunning: closeTimer.running
    readonly property bool contentInteractive: popup.interactable
    property bool open: false
    property bool widgetHovered: false
    property bool popupHovered: false
    // Keep the full-screen layer-shell surface absent until a popup owns it.
    property bool surfaceActive: false
    property string direction: "down"
    property real anchorX: 0
    property real screenWidth: 1920
    property real screenHeight: 1080
    property int effectiveBarHeight: 48
    property int floatingMargin: 4
    property real intentScreenWidth: 0
    property real intentScreenHeight: 0
    property real intentBarHeight: 0
    property real intentFloatingMargin: -1
    property bool popupHoverWasActive: false
    property bool widgetHoverWasSet: false
    function setReducedMotionOverride(v) { MotionTokens.reducedMotionOverride = v }

    property real displayX: 0
    property real displayY: 0
    property real displayWidth: 260
    property real displayHeight: 1
    property real targetX: 0
    property real targetY: 0
    property real targetWidth: 260
    property real targetHeight: 1
    // Shared replacement glide progress: 0→1 per replacement, 1 = settled.
    // intent = newest accepted (diagnostics); currentIntent = rendered.
    property real transitionProgress: 1
    // How long the next geometry glide runs. An INTERRUPTED replacement (one that
    // lands while the reveal is still in flight) starts with a HOLD (fast token)
    // that only reaches the commit threshold; a settled replacement has no clock
    // at all any more (see scheduleExchangeCommit), and every real glide resets
    // this to medium, so a hold can never leave a later retarget hurried.
    property int glideDuration: MotionTokens.reducedMotion ? 0 : MotionTokens.medium
    readonly property real exchangeThreshold: 0.45
    property real _startX: 0
    property real _startY: 0
    property real _startW: 260
    property real _startH: 1
    property real _targetSnapX: 0
    property real _targetSnapY: 0
    property real _targetSnapW: 260
    property real _targetSnapH: 1
    property bool _exchangeCommitted: false
    property var _transitionOutgoingIntent: null
    property int _deferredRebaseSerial: -1
    // Set when a new intent arrives while the exit reveal still owns the
    // surface: onOpenChanged then reverses the reveal instead of snapping.
    property bool _reviving: false
    // Stable travel distance for the current reveal/exit cycle.
    property real revealDistance: 1
    // Left-flip state for edge tray submenus: the container expands left
    // while both layers glide right by the same delta (contentShiftX), so
    // the primary column never moves on screen. flipBaseX is the primary's
    // pinned left edge; the flip releases once the container glides home.
    property bool submenuFlipped: false
    property real flipBaseX: 0
    property real contentShiftX: submenuFlipped ? flipBaseX - displayX : 0
    // Keep the reveal viewport large enough while displayed geometry morphs.
    readonly property real revealViewportHeight: Math.max(root.displayHeight,
            root.targetHeight, root.revealDistance, 1)
    // The open tray submenu is the only intentional content overflow: its
    // surface sticks out sideways past the 260-wide slot. The outgoing layer
    // only counts while its exchange is still mounted; after settle its
    // payload clears and its stale progress must not hold the clip open.
    readonly property bool traySubmenuOverflowActive: (popupActions
            && popupActions.trayMenuContent
            && Number(popupActions.trayMenuContent.submenuProgress) > 0)
        || (root._transitionOutgoingIntent !== null
            && popupActionsOutgoing
            && popupActionsOutgoing.trayMenuContent
            && Number(popupActionsOutgoing.trayMenuContent.submenuProgress) > 0)

    // Only a submenu the user is actually pointing at may widen the slot. A
    // retracting one must not: closing takes MotionTokens.settingsSidebarFade
    // (500ms), so a fast sweep between two tray icons lands the next icon's menu
    // while the previous icon's second level is still at full extension. The
    // outgoing body counts as attached while it is closing or retracting, which
    // is exactly when its panel is being replaced - and its surface reaches to
    // 504px inside a 443px panel, which is the "menu beside the menu" frame.
    readonly property bool traySubmenuPanelAttached: (popupActions
            && popupActions.trayMenuContent
            && String(popupActions.trayMenuContent.submenuPhase || "") !== "closing"
            && String(popupActions.trayMenuContent.submenuPhase || "") !== "closed"
            && Number(popupActions.trayMenuContent.submenuProgress) > 0)
        || (root._transitionOutgoingIntent !== null
            && popupActionsOutgoing
            && popupActionsOutgoing.trayMenuContent
            && String(popupActionsOutgoing.trayMenuContent.submenuPhase || "") !== "closing"
            && String(popupActionsOutgoing.trayMenuContent.submenuPhase || "") !== "closed"
            && Number(popupActionsOutgoing.trayMenuContent.submenuProgress) > 0)

    readonly property real activeScreenWidth: intentScreenWidth > 0 ? intentScreenWidth : screenWidth
    readonly property real activeScreenHeight: intentScreenHeight > 0 ? intentScreenHeight : screenHeight
    readonly property real activeBarHeight: intentBarHeight > 0 ? intentBarHeight : effectiveBarHeight
    readonly property real activeFloatingMargin: intentFloatingMargin >= 0 ? intentFloatingMargin : floatingMargin

    // Expose the two-layer slots generically; host owns only the surface.
    readonly property alias sidebarData: popup.sidebarData
    readonly property alias contentData: popup.contentData
    readonly property alias popupItem: popup
    readonly property alias popupContainerItem: popupGeometry
    readonly property alias popupViewportItem: popupViewport
    // Reads through to the republished handle rather than aliasing it. An alias
    // target must be an id, and `contextPopupActions` is now an id *inside* the
    // content slot's Component, which the enclosing scope cannot see - aliasing
    // it failed the whole config to load with "Invalid alias reference". The
    // republished property is the same object, one hop further, and stays
    // defined-null before the first popup instead of undefined.
    readonly property var contextActions: root.contextPopupActions

    // The bodies behind the two slot subtrees - two identities, two action
    // bodies, two context bodies - are the most expensive thing this host
    // constructs, and they were constructed on every screen at every shell start
    // for a popup nobody had asked for yet: the surface they paint into stays
    // unmapped until `surfaceActive` flips, but `visible: false` still builds a
    // subtree (only `Loader.active` does not). Measured headlessly against this
    // file: 238ms cold for the action bodies and 100ms cold for the identities,
    // per screen, per start - 338ms of a startup nobody ever sees. Both subtrees
    // are therefore loaded on the first popup intent and latched on: a session
    // that has shown one popup never pays it again, and the teardown paths
    // (which clear currentIntent) cannot re-arm or oscillate it.
    property bool _popupBodiesArmed: false
    // The content slot Item stays eager and becomes the loaded content, so every
    // body keeps the parent, the size bindings and the stacking order it had
    // inline. Both loaders are deliberately left unsized: QQuickLoader copies its
    // own size onto the loaded item whenever it has one, which would replace the
    // slot's own width/height bindings with a duplicate of them.
    readonly property var bodySlot: bodyLoader.item
    // An id declared inside a Loader's Component is not visible from the
    // enclosing scope, so the content slot republishes the two bodies the host
    // measures and reads the tray menu from. Null until the first intent
    // commits, which is why every reader below null-checks.
    readonly property var popupActions: root.bodySlot ? root.bodySlot.actionsBody : null
    readonly property var popupActionsOutgoing: root.bodySlot
        ? root.bodySlot.outgoingActionsBody : null
    readonly property var contextPopupActions: root.bodySlot ? root.bodySlot.contextBody : null

    signal actionRequested(string action)
    signal closeRequested()

    // Stop the volume panel's process-backed route poll as the popup closes.
    // Driven from here rather than from the body because a body cannot see the
    // host hide the whole surface: its own `visible` stays true through a close,
    // so a body-side visibility handler would leave pactl polling forever.
    onCloseRequested: {
        if (popupActions && popupActions.stopRoutePolling)
            popupActions.stopRoutePolling()
        if (popupActionsOutgoing && popupActionsOutgoing.stopRoutePolling)
            popupActionsOutgoing.stopRoutePolling()
    }

    // Identity travels its own height; content starts further away, matching
    // the settings panel's shorter-rail / longer-content stagger. A body-only
    // intent has no rail to stagger, so its travel collapses to the same
    // one-pixel seam the two-layer layout leaves between the layers.
    readonly property bool identityHidden: !!(currentIntent && currentIntent.noIdentity)
    // Rail height for the identity layer of ONE intent: the shared 48, or 0 for
    // a body-only intent (the mod-key window hint). Per face, because the rail
    // that is leaving does not stop existing when a body-only panel arrives -
    // the exchange band interpolates between the two, which is also what makes
    // the body slide up as the band collapses instead of snapping at settle.
    readonly property real identityHeight: root.identityHidden ? 0 : 48
    readonly property real travelSign: root.direction === "up" ? 1 : -1
    readonly property real identityTravel: root.identityHidden ? 1
            : Math.max(Number(popup.sidebarLayer.height),
            Number(popup.sidebarLayer.implicitHeight), 48) + 1
    readonly property real contentTravel: root.revealDistance + 1
    readonly property real identityOffset: root.travelSign * root.identityTravel
    readonly property real slideOffset: root.travelSign * root.contentTravel
    // Content slide runs on its own clock after the exchange (the geometry
    // glide's eased tail is too abrupt). ONE clock drives the seam, the frame
    // size and the rail band, so width, height and translation cannot disagree
    // about the phase of the replacement.
    // One clock for the whole handoff: the seam, the frame width, the geometry
    // and the height all ride `contentSlideProgress`. `page` (320ms) rather than
    // `slow` (240ms), because the switch has to be readable as a slide at all.
    // Measured on the seam's own travel (260px, the widget column): at 240ms,
    // 80% of the travel was already spent in the first 100ms and 96% by 160ms,
    // which is why a fast hover between two widgets read as "the content simply
    // swapped". OutCubic at 320ms covers 68% in the same 100ms and keeps 80ms of
    // visible settle; the popup's own reveal (OutQuint, settingsSlide 600ms)
    // covers 60% in that 100ms, so this is the same rate, one step quicker. The
    // shortened leg (a third intent arriving mid-slide) continues this curve, so
    // BarPopupMotion.shortenedSlide keeps receiving the full duration.
    readonly property int handoffDuration: MotionTokens.reducedMotion
            ? 0 : MotionTokens.page
    property real contentSlideProgress: 0
    property int contentSlideSign: 1
    // A third intent arriving mid-slide shortens the leaving leg
    // (BarPopupMotion.shortenedSlide). `_slideShortened` makes that terminal for
    // the leg: the same slide is never accelerated twice, so a sweep across
    // several icons cannot produce repeated speed changes inside one leg.
    property bool _slideShortened: false
    // Bezier control-point y of the shortened leg: its initial slope is 3x this.
    property real _slideShortRatio: 1
    // The shortened leg's continuation curve, as the same 3-point form
    // MotionTokens' easing presets use: (1/3, ratio), (2/3, 1), (1, 1).
    readonly property var _slideShortCurve: [1 / 3, root._slideShortRatio, 2 / 3, 1, 1, 1]
    // Heights latched at the commit point, from the panel that is still on
    // screen. The outgoing body cannot be measured through its intent (the
    // intent only names a face, and its body slot is now the incoming one), and
    // re-deriving it would hand the exchange a number the user never saw.
    property real _exchangeFromHeight: 0
    property real _exchangeFromRailHeight: 0
    // The rect that was ON SCREEN when the exchange committed. The slide clock
    // renders the frame from this rect to the arriving intent's own committed
    // rect (see applyExchangeProgress), so position and size move in the same
    // frames as the seam and the frame width.
    property real _exchangeFromDisplayX: 0
    property real _exchangeFromDisplayY: 0
    property real _exchangeFromDisplayW: 0
    property real _exchangeFromDisplayH: 0
    // A new tray measurement can arrive as a batch. The height offset keeps
    // the visible clip continuous while the measured endpoint changes.
    property real _heightEndpoint: 0
    property real _heightLag: 0
    property real _trayColumnHeight: -1

    // THE INTERRUPTED EXCHANGE. A replacement that lands while the reveal is
    // half way (a long tray menu being closed and taken over by a bar widget's
    // hint, or one still opening) does not own a frame of its own: the reveal
    // clock it inherits publishes a translate for a travel distance captured
    // from a panel it is no longer painting. Measured on the desktop from the
    // `closing-to-hint` run: pointer request at 293.6px of visible tray body,
    // then 379.9px before the horizontal slide even started, then 332px - the
    // outgoing was REVEALED by the revive, and the arriving face was still
    // 300px above the viewport when the frame stopped shrinking, so it popped
    // in at the end.
    //
    // So an interruption captures what the pointer is actually looking at - the
    // visible intersection of the rail band and of the body window with the
    // viewport, in viewport coordinates - freezes the reveal where it stood, and
    // then runs the whole exchange off the slide's single progress:
    //
    //   * the frame converges from that visible contour to the incoming face's
    //     own resting rect, so the arriving face is placed where it will rest
    //     and revealed by the frame instead of inheriting a fraction and a
    //     distance that belong to the panel it replaces;
    //   * the outgoing keeps the rows it had already exposed, pinned, and is cut
    //     by the same frame on its way out - it never reveals its hidden part.
    //
    // Both placements are expressed against the LIVE layer origins below, so a
    // container that re-anchors itself (the bottom bar's) moves the frame with
    // it instead of dragging the frozen panel along.
    property bool _interruptHold: false
    property real _interruptReveal: 0
    property real _interruptBodyTop: 0
    property real _interruptBodyHeight: 0
    property real _interruptBandTop: 0
    property real _interruptBandHeight: 0

    // Where the two reveal-translated layers actually paint, in viewport
    // coordinates. Read through TwoLayerPopup's own public contract
    // (`offset * (1 - progress)`) rather than through mapToItem: a mapping is
    // not a property read, so a binding on it never re-evaluates when an
    // ancestor moves.
    readonly property real _bodyLayerBaseY: popupContainer.y
            + Number(popup.contentLayer.y)
    readonly property real _bodyLayerOriginY: root._bodyLayerBaseY
            + Number(popup.contentOffset) * (1 - Number(popup.contentRevealProgress))
    readonly property real _bandLayerBaseY: popupContainer.y
            + Number(popup.sidebarLayer.y)
    readonly property real _bandLayerOriginY: root._bandLayerBaseY
            + Number(popup.sidebarOffset) * (1 - Number(popup.sidebarRevealProgress))

    // The incoming face's resting rects, in the same coordinates: the window it
    // owns, the rail band above it. Derived from the same anchored layout the
    // container uses, so "its own fully opened rest" is one answer and not a
    // second copy of the layout.
    readonly property real _restBodyHeight: root.popupHeightForIntent(root.currentIntent)
    readonly property real _restContainerY: root.direction === "up"
            ? Math.max(0, popupViewport.height - root.identityHeight
                - root._restBodyHeight - 1)
            : root.targetY - popupViewport.y
    readonly property real _restSlotY: root.direction === "up" ? 0
            : Math.max(0, root.identityHeight - 1)
    readonly property real _restSidebarY: root.direction === "up"
            ? Math.max(0, root._restBodyHeight - 1) : 0
    readonly property real _restBodyTop: root._restContainerY + root._restSlotY
    readonly property real _restBodyBottom: root._restBodyTop + root._restBodyHeight
    readonly property real _restBandTop: root._restContainerY + root._restSidebarY
    readonly property real _restBandBottom: root._restBandTop + root.identityHeight

    // True while the exchange is painting the interrupted geometry: the capture
    // exists AND the commit has landed (before it, the pre-commit hold is the
    // captured frame itself, because nothing but the frozen reveal places it).
    readonly property bool _interruptFraming: root._interruptHold && root.exchangeMounted
    property real _interruptExitDistance: 0
    readonly property real _interruptExitShift: root._interruptFraming && root._interruptReveal > 0
            ? root.travelSign * root._interruptExitDistance
                * Math.max(0, 1 - popup.revealProgress / root._interruptReveal) : 0
    readonly property real _interruptProgress: Math.max(0,
            Math.min(1, Number(root.contentSlideProgress)))
    readonly property real _interruptFromBodyTop: Math.max(0, root._interruptBodyTop)
    readonly property real _interruptFromBodyBottom: Math.min(popupViewport.height,
            root._interruptBodyTop + root._interruptBodyHeight)
    readonly property real _interruptRestBodyTop: Math.max(0, root._restBodyTop)
    readonly property real _interruptRestBodyBottom: Math.min(popupViewport.height,
            root._restBodyBottom)
    // The BODY contour of the moving frame: the body window's own near and far
    // edges, from what was captured to the arriving face's resting rect.
    readonly property real _interruptBodyFrameTop: root._interruptFromBodyTop
            + (root._interruptRestBodyTop - root._interruptFromBodyTop)
                * root._interruptProgress
            - (root.direction === "up" ? root._heightLag : 0)
    readonly property real _interruptBodyFrameBottom: root._interruptFromBodyBottom
            + (root._interruptRestBodyBottom - root._interruptFromBodyBottom)
                * root._interruptProgress
            // A late row batch moves the arriving face's measured endpoint. The
            // same residual the uninterrupted path keeps (see setHeightEndpoint)
            // is carried here, so an arrival mid-interruption does not step the
            // frame while its owner eases the offset away.
            + (root.direction === "down" ? root._heightLag : 0)

    // Each section background meets the painted edge of its own rail.
    // Intersect the rail's fixed span with the moving rail clip to find it.
    readonly property real _interruptIncomingRailEdge: root.direction === "up"
            ? Math.max(root._interruptBandFrameTop, root._interruptRestBandTop)
            : Math.min(root._interruptBandFrameBottom, root._interruptRestBandBottom)
    readonly property real _interruptOutgoingRailEdge: root.direction === "up"
            // Bounded by the captured body's far edge: the leaving face may not
            // be revealed past the contour the pointer was looking at.
            ? Math.min(Math.max(root._interruptBandFrameTop, root._interruptFromBandTop),
                root._interruptFromBodyBottom)
            : Math.min(root._interruptBandFrameBottom, root._interruptFromBandBottom)

    // Extend the background clip toward the bar enough to cover both seams.
    // The row clip continues to use the original body contour.
    readonly property real _interruptFrameTop: root.direction === "up"
            ? root._interruptBodyFrameTop
            : Math.min(root._interruptBodyFrameTop,
                root._interruptIncomingRailEdge, root._interruptOutgoingRailEdge)
    readonly property real _interruptFrameBottom: root.direction === "up"
            ? Math.max(root._interruptBodyFrameBottom,
                root._interruptIncomingRailEdge, root._interruptOutgoingRailEdge)
            : root._interruptBodyFrameBottom
    readonly property real _interruptFrameHeight: Math.max(1,
            root._interruptFrameBottom - root._interruptFrameTop)

    // Only the arriving section can grow past the captured body's far edge.
    function _interruptSectionRect(edge, outgoing) {
        var up = root.direction === "up"
        var top = root._interruptFrameTop
        var bottom = root._interruptFrameBottom
        if (up) {
            var start = outgoing ? Math.max(top, root._interruptFromBodyTop) : top
            var end = Math.min(bottom, Math.max(edge + 1, root._interruptBodyFrameBottom))
            if (outgoing)
                end = Math.min(end, root._interruptFromBodyBottom)
            return { "y": start - top, "height": Math.max(0, end - start) }
        }
        var bodyTop = outgoing ? root._interruptFromBodyTop : root._interruptRestBodyTop - 1
        var near = Math.max(top, Math.min(edge, Math.max(root._interruptBodyFrameTop, bodyTop)))
        var far = outgoing ? Math.min(bottom, root._interruptFromBodyBottom) : bottom
        return { "y": near - top, "height": Math.max(0, far - near) }
    }
    readonly property var _interruptIncomingSection:
            root._interruptSectionRect(root._interruptIncomingRailEdge, false)
    readonly property var _interruptOutgoingSection:
            root._interruptSectionRect(root._interruptOutgoingRailEdge, true)
    readonly property real _interruptFromBandTop: Math.max(0, root._interruptBandTop)
    readonly property real _interruptFromBandBottom: Math.min(popupViewport.height,
            root._interruptBandTop + root._interruptBandHeight)
    readonly property real _interruptRestBandTop: Math.max(0, root._restBandTop)
    readonly property real _interruptRestBandBottom: Math.min(popupViewport.height,
            root._restBandBottom)
    readonly property real _interruptBandFrameTop: root._interruptFromBandTop
            + (root._interruptRestBandTop - root._interruptFromBandTop)
                * root._interruptProgress
    readonly property real _interruptBandFrameBottom: root._interruptFromBandBottom
            + (root._interruptRestBandBottom - root._interruptFromBandBottom)
                * root._interruptProgress
    readonly property real _interruptBandFrameHeight: Math.max(0,
            root._interruptBandFrameBottom - root._interruptBandFrameTop)

    // Capture the frame the pointer is looking at, and stop the reveal that
    // owns it. Called from beginIntentReplacement(), i.e. before updateIntent()
    // revives the surface (onOpenChanged) and before the old opening's timer can
    // advance the reveal any further - both of those used to move the outgoing
    // panel out from under the pointer in the very frame it was left.
    function captureInterruptedExchange() {
        if (root._interruptHold || MotionTokens.reducedMotion)
            return false
        var reveal = Number(popup.revealProgress)
        // Zero reveal is the immediate-replacement path (nothing is painted to
        // preserve) and full reveal has no reveal geometry to inherit.
        if (!(reveal > 0.001 && reveal < 0.999))
            return false
        if (!root._contentSlot())
            return false
        // Read the frame BEFORE the hold is set. `exchangeWindowHeight` answers
        // `_interruptBodyHeight` while the hold is up, so latching after the flag
        // captured the PREVIOUS interruption's height: measured on the desktop,
        // a short hint replaced by a tall tray started its exchange with a 624px
        // body because the value it latched was the last tray's.
        var bodyTop = root._bodyLayerOriginY
        var bodyHeight = Math.max(1, Number(root._contentWindowHeight()))
        var bandTop = root._bandLayerOriginY
        var bandHeight = Math.max(0, Number(root.exchangeRailHeight))
        revealMotion.stop()
        // This exchange now owns the reveal: a partial-leave retract that was
        // running is superseded (the hold freezes the frame it had reached).
        root._partialRetract = false
        root._interruptHold = true
        root._interruptReveal = reveal
        root._interruptExitDistance = 0
        root._interruptBodyTop = bodyTop
        root._interruptBodyHeight = bodyHeight
        root._interruptBandTop = bandTop
        root._interruptBandHeight = bandHeight
        root.debugLog("interrupt", {
            "reveal": Math.round(reveal * 1000) / 1000,
            "bodyTop": Math.round(root._interruptBodyTop * 10) / 10,
            "bodyH": Math.round(root._interruptBodyHeight * 10) / 10,
            "bandTop": Math.round(root._interruptBandTop * 10) / 10,
            "bandH": Math.round(root._interruptBandHeight * 10) / 10,
        })
        return true
    }

    // True while the slide clock owns the rendered frame. Everything that used
    // to write display* from the geometry glide has to re-lerp instead of
    // rebasing or snapping: display* IS the exchange's output for those frames.
    readonly property bool exchangeSlideOwnsGeometry: root._exchangeCommitted
            && root.exchangeMounted && !MotionTokens.reducedMotion

    // One replacement, one clock. The frame is rendered from the rect the user
    // was already looking at to the rect the arriving intent commits, at the
    // same progress that places the seam and morphs the frame width. Written as
    // one function because it was two clocks and they disagreed: X rode the
    // geometry glide (OutQuint, front-loaded) while the width rode the slide
    // (OutCubic, later), and a window-hint(748) -> tray(260) hop therefore
    // travelled ~360px sideways at its OLD width first - measured on the
    // desktop at x 466.6 w 748 -> x 609.6 w 748 -> x 1009.7 w 651.5 for a
    // destination of x 1030 w 260. Same progress, same frames: the panel can no
    // longer arrive before it has shrunk, or shrink after it has arrived.
    //
    // Nothing here re-commits geometry per frame: target* is written once, at
    // the commit, so the layer-shell region and the surface rect stay put.
    function applyExchangeProgress() {
        if (!root.exchangeMounted || !root._exchangeCommitted)
            return
        var p = Math.max(0, Math.min(1, Number(root.contentSlideProgress)))
        root.displayX = root._exchangeFromDisplayX
            + (root.targetX - root._exchangeFromDisplayX) * p
        root.displayY = root._exchangeFromDisplayY
            + (root.targetY - root._exchangeFromDisplayY) * p
        root.displayWidth = root._exchangeFromDisplayW
            + (root.targetWidth - root._exchangeFromDisplayW) * p
        root.displayHeight = root._exchangeFromDisplayH
            + (root.targetHeight - root._exchangeFromDisplayH) * p
    }

    // THE EXCHANGE FRAME. Width comes from the seam (see
    // BarPopupMotion.exchangeGeometry): it interpolates between the outgoing
    // face and the incoming one on the slide clock, so at commit it is the panel
    // that was already painted and at settle the one that stays.
    readonly property bool exchangeMounted: root._transitionOutgoingIntent !== null
    readonly property bool outgoingIdentityHidden: !!root._transitionOutgoingIntent
            && root._transitionOutgoingIntent.noIdentity === true
    readonly property var exchangeGeometry: BarPopupMotion.exchangeGeometry({
        "committed": root.exchangeMounted && root._exchangeCommitted,
        "fromWidth": root.outgoingFaceWidth,
        "toWidth": root.incomingFaceWidth,
        "sign": root.contentSlideSign,
        "slide": root.contentSlideProgress,
    })
    readonly property var incomingPaint: BarPopupMotion.panelPaint(root.exchangeGeometry, false)
    readonly property var outgoingPaint: BarPopupMotion.panelPaint(root.exchangeGeometry, true)
    readonly property real exchangeProgress: root.exchangeGeometry.progress
    readonly property real exchangeFaceWidth: Number(root.exchangeGeometry.width)
    // The height follows the exchange through to its measured endpoint. A late
    // tray batch can carry a visual offset across settle until it reaches zero.
    readonly property real heightProgress: root.exchangeMounted
            ? root.exchangeProgress : 1
    readonly property real exchangeFromHeight: root.exchangeMounted
            ? root._exchangeFromHeight : root._heightEndpoint
    readonly property real exchangeWindowHeight: root._interruptHold
            && root._interruptBodyHeight > 0 && !root.exchangeMounted
            // PRE-COMMIT HOLD: the pre-commit glide buys the arriving body a
            // few frames to lay out, and the endpoint is already free to move.
            // Letting it through would shrink the frame while the old panel is
            // still the one painted in it - the 379.9px -> 332px step below.
            ? root._interruptBodyHeight
            : root._heightEndpoint > 0
            ? Math.max(1, root.exchangeFromHeight
                + (root._heightEndpoint - root.exchangeFromHeight) * root.heightProgress
                + root._heightLag)
            : root.popupHeightForIntent(root.currentIntent)
    // The identity band. A body-only incoming must not erase the rail that is
    // still leaving, so the band is the interpolation of the two faces' own rail
    // heights (48 or 0) rather than the incoming intent's answer alone.
    readonly property real exchangeRailFrom: root.exchangeMounted
            ? root._exchangeFromRailHeight : root.identityHeight
    readonly property real exchangeRailHeight: root.exchangeRailFrom
            + (root.identityHeight - root.exchangeRailFrom) * root.exchangeProgress

    function startReveal(target) {
        // A confirmed close continues the retract that began on leave.
        if (target <= 0.001 && root._retractingReveal) {
            root._openingPausedForLeave = false
            return
        }
        root._partialRetract = false
        root._openingPausedForLeave = false
        revealMotion.stop()
        var dist = Math.abs(target - popup.revealProgress)
        if (dist < 0.001) {
            popup.revealProgress = target
            if (root.open && root._interruptFraming && root.contentSlideProgress >= 1)
                root.settleContentSlide()
            return
        }
        // THE SETTINGS OVERLAY'S RECIPE, on both legs - `settingsSlide` as the
        // base, `OutQuint` opening and `InQuad` closing, the pair
        // `LazerSettingsOverlay` runs (`panelEnterDuration` / `panelExitDuration`).
        // One rhythm for the whole shell: the bar's popups and the settings panel
        // are opened from the same bar by the same hand, and two surfaces that
        // arrive at different speeds read as two shells.
        //
        // The one popup-specific term is the DISTANCE scaling below, which the
        // settings overlay does not need: its panel always travels the same road,
        // while a popup reveal can be interrupted half-open and has to resume at
        // proportional speed rather than jumping or lingering.
        //
        // WHY THE LEAVE KEEPS THE SLOW `InQuad`. A `page`/`OutCubic` retract was
        // tried here (320ms, first 2% at 3ms) and read as TOO FAST against the
        // rest of the popup: it left before the eye had followed the arrival. The
        // 'frozen at full size, then it plays the exit' complaint that motivated
        // it was measured off a 60fps recording and turned out to be the ARRIVAL,
        // not the exit - the card's lower edge was still growing on the frame the
        // exit armed, because the close timer started the reveal on top of a
        // handoff that was still travelling. That is fixed where it belongs (the
        // close timer now holds the exit until the slide lands, see
        // tryClose), so this leg can stay on the shell's own exit rhythm.
        //
        // The dead head is real but it is its own dial: `InQuad` covers 2% in 85ms
        // of 600, which is what a pull-away should read like next to an arrival
        // that lands in `page`. If a future pass wants motion in the first frames
        // anyway, `OutCubic` at the same 600ms covers 5ms/42%/70% at 0/100/200ms -
        // same total time, only the head moves. Do not shorten the duration for
        // it: that is the change that made it feel abrupt.
        var base = MotionTokens.reducedMotion ? MotionTokens.fast : MotionTokens.settingsSlide
        revealMotion.duration = Math.max(MotionTokens.fast, Math.round(base * dist))
        revealMotion.easing.type = target >= popup.revealProgress ? Easing.OutQuint : Easing.InQuad
        revealMotion.to = target
        revealMotion.restart()
    }

    // Reuse the settings-panel diagnostics channel so one IPC switch turns on
    // both surfaces; every popup decision is logged without adding an owner.
    readonly property bool debugEnabled: Services.SettingsService.hoverDebugEnabled
    // Push the debug switch into the tray content so its hover exits are traced
    // on the same switch. A singleton write from here, not a separate owner.
    onDebugEnabledChanged: {
        var tc = root._trayContent()
        if (tc)
            tc.debugLeave = root.debugEnabled
    }
    property string _lastDebugSignature: ""
    // Set by every hover-exit path, with the pointer's last known position in
    // region coordinates. The close decision treats "no owner has hover" as
    // "the user left", which is wrong when the compositor dropped focus while
    // the pointer sat inside the region — this is what tells the two apart.
    property string _lastLeave: "none"
    property bool _hasRevealed: false
    // Counts every surface-visible transition. A layer-shell surface that is
    // unmapped and remapped loses pointer focus outright: the compositor sends
    // leave and nothing re-enters until the pointer physically moves, which
    // looks exactly like "the panel is there but nothing on it reacts". The
    // counter makes that churn visible in the timeline instead of inferred.
    property int _mapChurn: 0
    // Counts geometry changes of the mask's Region item, each of which
    // silently re-commits set_input_region and makes the compositor re-evaluate
    // pointer focus. _mapChurn only counts surface visibility, so it reported a
    // stable "1" while the region was in fact sweeping 260 -> 504.
    property int _regionCommits: 0
    // Last content height that was actually measured. A body whose rows have not
    // been measured yet reports 0, and collapsing the slot to 1px in that window
    // let a still-painting menu render outside its own clip. Holding the last
    // real height keeps the clip sized to the content until a new one arrives.
    property real _lastMeasuredHeight: 0
    // The input region's rect in viewport coordinates, latched as one value per
    // commit. Assigning an object swaps all four geometry properties at once,
    // which is one region re-commit instead of four.
    property var regionRect: ({ "x": 0, "y": 0, "width": 260, "height": 1 })
    readonly property Item _regionItem: popupInputRegion
    onSurfaceActiveChanged: root._noteMap("surfaceActive")
    // The popup surface's own unfiltered pointer position, in container
    // coordinates. Survives the leave, so it records where the pointer was when
    // the surface lost it.
    property var _lastRawPoint: null
    property string _lastDeparture: "none"
    // True when the most recent tray departure was reported from inside the
    // committed input region, i.e. the pointer was still over the popup. The
    // close timer consults this; see the comment there.
    property bool _departureInsideRegion: false
    // Re-arms allowed for inside-region departures before the popup closes
    // anyway. Bounded on purpose: the pointer really can leave, and a popup that
    // refuses to close is worse than one that closes a beat early.
    property int _regionLeaveBudget: 3

    // A pre-reveal surface can already receive Wayland pointer events. It
    // becomes a hover owner once the menu starts painting.
    readonly property bool popupPainted: popup.revealProgress > 0
    // The pointer's last unfiltered answer, kept apart from `popupHovered` so
    // the two can be combined: `popupPainted` changes while the pointer stands
    // still (the reveal starts above it, the retract finishes under it) and the
    // compositor sends no new hover event for that.
    property bool _pointerInPopup: false

    function _syncPopupHovered() {
        root.popupHovered = root._pointerInPopup && root.popupPainted
    }

    onPopupPaintedChanged: root._syncPopupHovered()

    // Tell the tray content whether our arrival is still travelling, so it holds
    // a second level back instead of mounting it inside the reveal (see
    // BarTrayMenuContent.hostRevealInFlight).
    Connections {
        target: popup
        function onRevealProgressChanged() {
            var tc = popupActions ? popupActions.trayMenuContent : null
            if (tc)
                tc.hostRevealInFlight = root.open
                        && popup.revealProgress > 0.001 && popup.revealProgress < 0.999
        }
    }

    // Only the trigger can authorize new hover content. Hovering the popup
    // itself keeps the already visible menu available for interaction.
    function canPresentIntent(intentObj) {
        return !!intentObj && (root.widgetHovered || String(intentObj.kind || "") === "context")
    }
    property bool _openingPausedForLeave: false
    // The reveal can retract while the hover handoff is still pending.
    property bool _partialRetract: false
    readonly property bool _retractingReveal: root._partialRetract
        && revealMotion.running && revealMotion.to <= 0.001

    function resumeOpeningForHover() {
        if (!root._openingPausedForLeave || !root.open)
            return
        root._openingPausedForLeave = false
        root.startReveal(1)
    }

    // An abandoned opening can release its input region immediately.
    function retireUnrevealed() {
        if (!root.open || root.popupPainted || root.canPresentIntent(root.currentIntent))
            return false
        root.debugLog("retired-unrevealed", {
            "face": root.popupFaceKind(root.currentIntent),
            "widgetHovered": root.widgetHovered, "popupHovered": root.popupHovered,
            "surfaceActive": root.surfaceActive })
        // Nothing is painted, so there is no tray submenu to retract: one can
        // only be opened from a pointer standing on a painted panel.
        root.dismissImmediately()
        // The bodies stay latched and may already have started their own work
        // (the volume panel's route poll) before the first reveal;
        // closeRequested is what stops it, and dismissImmediately() deliberately
        // does not emit it.
        root.closeRequested()
        return true
    }

    // Start retracting a partially opened menu during the handoff grace.
    // An active exchange still owns its own frame and exit placement.
    function retractPartialReveal() {
        if (root.exchangeMounted || root.popupHovered || root.canPresentIntent(root.currentIntent))
            return
        var progress = Number(popup.revealProgress)
        if (progress <= 0 || progress >= 1 || root._retractingReveal)
            return
        // Same base as the full retract in `startReveal`: an abandoned opening
        // leaves at the shell's exit pace, scaled by how much of it is standing.
        var base = MotionTokens.reducedMotion ? MotionTokens.fast : MotionTokens.settingsSlide
        revealMotion.stop()
        revealMotion.duration = Math.max(MotionTokens.fast, Math.round(base * progress))
        revealMotion.easing.type = Easing.OutCubic
        revealMotion.to = 0
        root._partialRetract = true
        root._openingPausedForLeave = true
        revealMotion.restart()
        root.debugLog("partial-retract", {
            "progress": Math.round(progress * 1000) / 1000,
            "duration": revealMotion.duration,
            "face": root.popupFaceKind(root.currentIntent) })
    }

    function noteLeave(source) {
        var tc = root._trayContent()
        var at = root._cursorInViewport(tc)
        var region = popupInputRegion
        var inside = at ? root._pointInRect(at.x, at.y, region) : false
        root._lastLeave = source + (at ? (" at " + at.x + "," + at.y
            + (inside ? " INSIDE" : " outside")) : " at none")
        root.debugLog("leave", { "source": root._lastLeave,
            "region": root._debugRect(region), "regionActive": root.surfaceActive,
            "widgetHovered": root.widgetHovered, "popupHovered": root.popupHovered })
    }

    function _debugRect(item) {
        if (!item)
            return { "x": 0, "y": 0, "width": 0, "height": 0 }
        return {
            "x": Math.round(Number(item.x) * 10) / 10, "y": Math.round(Number(item.y) * 10) / 10,
            "width": Math.max(0, Math.round(Number(item.width) * 10) / 10),
            "height": Math.max(0, Math.round(Number(item.height) * 10) / 10),
        }
    }

    // Every geometry change of the mask's Region item silently re-commits
    // set_input_region, and the compositor re-evaluates pointer focus on each
    // one. _mapChurn only counted surface visibility, so it reported a stable
    // "1" while the region was in fact sweeping 260 -> 504 across the open.
    Connections {
        target: popupInputRegion
        function onXChanged() { root._regionCommits += 1 }
        function onYChanged() { root._regionCommits += 1 }
        function onWidthChanged() { root._regionCommits += 1 }
        function onHeightChanged() { root._regionCommits += 1 }
    }

    // The viewport's own y offset, needed to express a screen-space target as a
    // viewport-space region rect. Read through a function because the region
    // rect is latched inside computeAndCommitTargets, which can run before the
    // viewport's geometry binding has settled on the first open.
    // The content slot's own enabled flag, read from the live item. A plain
    // traversal rather than a stored reference, because the slot is rebuilt
    // whenever the popup's content is exchanged, and it lives behind the body
    // Loader (see _popupBodiesArmed) - so the walk steps into whatever the loader
    // is currently showing. Before the first intent there is nothing to step
    // into, and this reports null ("unmeasured") rather than "disabled".
    function _contentSlotEnabled() {
        var slot = root._contentSlot()
        return slot ? slot.enabled === true : null
    }

    function _contentSlot() {
        var host = popupItem ? popupItem.contentLayer : null
        if (!host)
            return null
        var found = null
        for (var i = 0; i < host.children.length; i++) {
            var child = host.children[i]
            if (!child)
                continue
            // A Loader's own objectName is the loader's; its `item` is the slot.
            var candidate = child.item ? child.item : child
            if (candidate && candidate.objectName === "popupContentSlot")
                found = candidate
        }
        return found
    }

    function _viewportY() {
        return popupViewport.y
    }

    // The rendered height of the content window: the exchange's "from"
    // dimension, read off the slot instead of recomputed. Latching what is on
    // screen is what makes the first frame of the exchange the frame the panel
    // already showed.
    function _contentWindowHeight() {
        var slot = root._contentSlot()
        var live = slot ? Number(slot.height) : 0
        return live > 0 ? live : root.popupHeightForIntent(root.currentIntent)
    }

    // The paint slots are ids of the Loader's inner scope, so they are found by
    // name the same way _contentSlot() finds its ancestor. Read this way the
    // snapshot reports what is on screen, not what the host believes it set.
    //
    // Depth-first, because the four bodies and the two section backdrops now sit
    // inside the exchange window (popupExchangeWindow) rather than directly under
    // the slot: the window is the clip owner, and a slot that is the input canvas
    // cannot also be the surface that cuts a sliding face.
    function _slotChild(name) {
        var slot = root._contentSlot()
        // Descend through the exchange window and its row clip only.
        return slot ? root._childByName(slot, name, 3) : null
    }

    function _childByName(host, name, depth) {
        if (!host)
            return null
        var children = host.children
        for (var i = 0; i < children.length; i++) {
            var child = children[i]
            if (!child)
                continue
            if (String(child.objectName) === name)
                return child
            if (depth > 1) {
                var nested = root._childByName(child, name, depth - 1)
                if (nested)
                    return nested
            }
        }
        return null
    }

    function _identityChild(name) {
        var host = popupItem ? popupItem.sidebarLayer : null
        if (!host)
            return null
        for (var i = 0; i < host.children.length; i++) {
            var child = host.children[i]
            if (!child)
                continue
            // Same Loader indirection as _contentSlot(): the loader carries its
            // own objectName, its `item` is the transition rail.
            var rail = child.item ? child.item : child
            if (!rail || String(rail.objectName) !== "popupIdentityTransition")
                continue
            for (var j = 0; j < rail.children.length; j++) {
                var bar = rail.children[j]
                if (bar && String(bar.objectName) === name)
                    return bar
            }
        }
        return null
    }

    // One layer of an exchange. `paint` is included next to the live opacity/x
    // on purpose: the descriptor saying one thing while the item paints another
    // is exactly the failure a boolean-driven exchange produces, and only the
    // two side by side show it.
    //
    // `faceWidth` is the single width that intent lays itself out at and
    // `canvasWidth` the region it may slide through; both are passed in rather
    // than read off the item, so a layer sized from a stale number cannot report
    // its own mistake as the expected value.
    function _debugPanel(item, faceWidth, canvasWidth) {
        if (!item)
            return null
        var entry = {
            "objectName": String(item.objectName || ""),
            // `opacity` alone cannot answer "is this slot painting": a slot with
            // `visible: false` still reads opacity 1, and so does a mounted
            // outgoing layer whose paint suppressed it. Both numbers are needed
            // before a frame can be judged.
            "visible": item.visible === true,
            "opacity": Number(item.opacity),
            "x": Math.round(Number(item.x) * 10) / 10,
            "width": Math.round(Number(item.width) * 10) / 10,
        }
        if (isFinite(Number(faceWidth)))
            entry["faceWidth"] = Math.round(Number(faceWidth) * 10) / 10
        if (isFinite(Number(canvasWidth)))
            entry["canvasWidth"] = Math.round(Number(canvasWidth) * 10) / 10
        // The identity rail fades its contents rather than itself, so its own
        // opacity stays 1 and reports nothing about the exchange.
        if (item.foregroundOpacity !== undefined)
            entry["foregroundOpacity"] = Number(item.foregroundOpacity)
        // Every slot carries BOTH numbers: `opacity` is what the item rendered
        // this frame, `paint` is the descriptor it read it from. A slot whose
        // paint says 0 while it rendered 1 (or the reverse) is a binding that
        // never took - and `paint.tainted` marks the outgoing layer the
        // descriptor suppressed before commit, so "no second face painted" is
        // visible in the snapshot instead of inferred from two opaque rows.
        if (item.paint !== undefined)
            entry["paint"] = item.paint
        return entry
    }

    function _noteMap(what) {
        root._mapChurn += 1
        root._regionCommits += 1
        root.debugLog("map", { "what": what, "active": root.surfaceActive,
            "visible": root.visible, "churn": root._mapChurn,
            "regionScene": root._sceneRect(popupInputRegion) })
    }

    function _pointInRect(px, py, rect) {
        if (px < 0 || !rect)
            return false
        return px >= rect.x && px <= rect.x + rect.width
            && py >= rect.y && py <= rect.y + rect.height
    }
    // Where the tray's remembered pointer sits inside the viewport the input
    // region is expressed in. Mapped through the live scene graph rather than
    // compared numerically: the memory is in tray-content coordinates, the
    // region in viewport coordinates, and the two differ by the container's
    // anchored position. Returns null when there is no memory at all, so
    // "no pointer" never reads as "pointer outside".
    function _cursorInViewport(tc) {
        if (!tc || Number(tc.lastCursorX) < 0)
            return null
        var p = tc.mapToItem(popupViewport, Number(tc.lastCursorX), Number(tc.lastCursorY))
        return { "x": Math.round(p.x * 10) / 10, "y": Math.round(p.y * 10) / 10 }
    }
    function _pointInRegion(tc) {
        var p = root._cursorInViewport(tc)
        return p ? root._pointInRect(p.x, p.y, popupInputRegion) : false
    }
    // Same rule for a rect: the inner item lives in its own parent's space, so
    // its corners are mapped up before they are compared. Comparing raw
    // geometry across spaces reports "outside" for everything anchored away
    // from the origin, which is how this block first claimed the submenu column
    // fell outside the region.
    function _rectInside(inner, outer) {
        if (!inner || !outer || !inner.mapToItem)
            return false
        var a = inner.mapToItem(popupViewport, 0, 0)
        var b = inner.mapToItem(popupViewport, inner.width, inner.height)
        return root._pointInRect(a.x, a.y, outer) && root._pointInRect(b.x, b.y, outer)
    }

    // Tray submenu internals: phase/geometry/highlight of the second level.
    // The host snapshot only sees the two layers, so the failure modes that
    // live inside the tray menu (cold fetch, anchor clamp, hover memory) are
    // invisible without this block.
    function _trayDebug() {
        var tc = root._trayContent()
        if (!tc)
            return null
        var anchorY = Number(tc.submenuAnchorBottomY)
        var view = tc.submenuViewport
        return {
            "phase": String(tc.submenuPhase || ""),
            "progress": Math.round(Number(tc.submenuProgress) * 1000) / 1000,
            "interactable": tc.submenuInteractable === true,
            "content": tc.hasSubmenuContent === true,
            "liveCount": Number(tc.liveCount),
            "rawCol": Math.round(Number(tc.rawColumnHeight)),
            "held": Math.round(Number(tc.heldHeight)),
            "flickH": Math.round(Number(tc.submenuAvailHeight) + anchorY),
            "anchorY": Math.round(anchorY),
            "avail": Math.round(Number(tc.submenuAvailHeight)),
            "body": Math.round(Number(tc.submenuBodyFull)),
            "surface": root._debugRect(tc.submenuSurface),
            "surfaceVisible": tc.submenuSurface.visible === true,
            "column": root._debugRect(tc.submenuColumn),
            "viewH": view ? Math.round(Number(view.height)) : -1,
            "viewContentH": view ? Math.round(Number(view.contentHeight)) : -1,
            "viewY": view ? Math.round(Number(view.y)) : -1,
            "viewInteractive": view ? view.interactive === true : false,
            "contentInteractive": root.contentInteractive,
            // Read the gate off the item it is applied to, not through the
            // property that drives it. `enabled: root.contentInteractive` on
            // popupContentSlot disables the ENTIRE content column — every tray
            // row and the whole submenu — while the popup's own HoverHandler,
            // which lives outside that column, keeps tracking the pointer
            // normally. That asymmetry is exactly what the failure looks like
            // from outside: the panel stays painted, nothing on it reacts.
            "contentEnabled": root._contentSlotEnabled(),
            "cursorX": Math.round(Number(tc.lastCursorX)),
            "cursorY": Math.round(Number(tc.lastCursorY)),
            "highlightSub": tc.highlightedSubmenuRow ? 1 : 0,
            "highlightRow": tc.highlightedRow ? 1 : 0,
        }
    }

    // The tray handle, resolved here because both debug blocks need it and it
    // is not a property of the root.
    // Which surface is entitled to the pixel the pointer was last seen on. The
    // notification host publishes its own claimed rect, so this needs no
    // reference into a surface the popup does not own.
    // Window-space rect of an item — the space wl_surface.set_input_region is
    // expressed in. Everything else in this snapshot is viewport-local.
    // NOTE: `mapToScene` does not exist in QML (C++ only), which silently made
    // this return null; `mapToItem(null, ...)` is the QML spelling of the same
    // mapping and resolves to the window's content item.
    function _sceneRect(item) {
        if (!item || !item.mapToItem)
            return null
        var a = item.mapToItem(null, 0, 0)
        var b = item.mapToItem(null, item.width, item.height)
        return {
            "x": Math.round(a.x * 10) / 10, "y": Math.round(a.y * 10) / 10,
            "width": Math.round((b.x - a.x) * 10) / 10,
            "height": Math.round((b.y - a.y) * 10) / 10,
        }
    }
    function _cursorInScene(tc) {
        if (!tc || Number(tc.lastCursorX) < 0)
            return null
        var p = tc.mapToItem(null, Number(tc.lastCursorX), Number(tc.lastCursorY))
        return { "x": Math.round(p.x * 10) / 10, "y": Math.round(p.y * 10) / 10 }
    }
    function _sceneCovers(tc) {
        var p = root._cursorInScene(tc)
        var r = root._sceneRect(popupInputRegion)
        if (!p || !r)
            return false
        return root._pointInRect(p.x, p.y, r)
    }

    function _thiefAt(p) {
        if (!p)
            return "none"
        if (PopupInputArbitration.coversPoint(p.x, p.y))
            return "notifications"
        return root._pointInRect(p.x, p.y, popupInputRegion) ? "popup" : "none"
    }

    function _trayContent() {
        return popupActions ? popupActions.trayMenuContent : null
    }

    // The tray content is swapped when the popup changes intent, so the debug
    // switch is re-pushed whenever that happens rather than relying on the
    // switch changing again.
    function _syncTrayDebug() {
        var tc = root._trayContent()
        if (!tc)
            return
        if (tc.debugLeave !== root.debugEnabled)
            tc.debugLeave = root.debugEnabled
        if (tc.debugEvents !== root.debugEnabled)
            tc.debugEvents = root.debugEnabled
        // The tray reports a departure with the position it still remembers, so
        // the host can judge the exit against the input region instead of
        // guessing from a memory it may already have lost.
        if (!tc.departuresWired) {
            tc.departuresWired = true
            tc.pointerDeparted.connect(function(x, y, source) {
                root.onTrayPointerDeparted(x, y, source)
            })
        }
    }

    // Region-relative judgement of a tray departure. This is the measurement
    // that was missing: the surface losing hover while the pointer is inside
    // the region is a compositor-side leave, and closing on it is what makes
    // the first expand unusable.
    function onTrayPointerDeparted(x, y, source) {
        var tc = root._trayContent()
        if (!tc || !isFinite(Number(x)) || !isFinite(Number(y))) {
            root._lastDeparture = String(source) + " at none"
            root._departureInsideRegion = false
            return
        }
        // No "x < 0 means no pointer" test here: the tray content slides in from
        // the right, so a real pointer can sit at a negative x in its own
        // coordinates. The tray emits only when it truly has a position.
        var p = popupViewport.mapFromItem(tc, Number(x), Number(y))
        var inside = root._pointInRect(p.x, p.y, popupInputRegion)
        root._lastDeparture = String(source) + " at " + Math.round(p.x * 10) / 10 + ","
            + Math.round(p.y * 10) / 10 + (inside ? " INSIDE" : " outside")
        root._departureInsideRegion = inside
        root.debugLog("depart", { "source": root._lastDeparture,
            "region": root._debugRect(popupInputRegion), "regionActive": root.surfaceActive,
            "widgetHovered": root.widgetHovered, "popupHovered": root.popupHovered })
    }

    function debugSnapshot() {
        root._syncTrayDebug()
        var tc = root._trayContent()
        return {
            "tray": root._trayDebug(),
            "input": {
                // The layer-shell mask is the only thing that decides whether the
                // compositor routes pointer events into this surface at all, so a
                // silent "no hover, no click" with healthy local state is
                // indistinguishable from a region that does not cover the point.
                "region": root._debugRect(popupInputRegion),
                "regionActive": root.surfaceActive,
                // Both must land inside the region for the submenu column to be
                // reachable: the pointer Qt last saw, and where the column band
                // actually is. Anything outside means the compositor, not the
                // tray content, dropped the event. The tray cursor memory lives
                // in tray-content coordinates, so it is mapped up into the
                // viewport the region is expressed in.
                "cursorInRegion": root._pointInRegion(tc),
                // The remembered pointer in the region's own space, so a lost
                // pointer can be located against the region without doing the
                // mapping by hand. null means "no pointer was ever seen here".
                "cursorAt": root._cursorInViewport(tc),
                "columnInRegion": root._rectInside(tc ? tc.submenuColumn : null,
                    popupInputRegion),
                // Which owner most recently reported the pointer gone. A close
                // with every hover owner false and the pointer still inside the
                // region means the compositor dropped focus, not the user.
                "lastLeave": String(root._lastLeave),
                // The tray's own departure, judged against the region. INSIDE
                // here means the pointer was demonstrably over us when the exit
                // fired, so treating it as the user leaving is what closes the
                // popup under the cursor.
                "lastDepart": String(root._lastDeparture),
                // The rival claim on the same pixels. The popup and the
                // notification host are both Top-layer surfaces and the client
                // cannot order them; the notification host maps later, so a
                // visible card sits above the popup. Recording its region turns
                // "the pointer was stolen" from an assumption into a check: if a
                // departure lands inside notifRegion, that is the thief.
                "notifRegion": {
                    "x": PopupInputArbitration.notifX,
                    "y": PopupInputArbitration.notifY,
                    "width": PopupInputArbitration.notifWidth,
                    "height": PopupInputArbitration.notifHeight,
                },
                "notifClaimsInput": Number(PopupInputArbitration.notifHeight) > 0,
                "pointerStolenBy": root._thiefAt(root._cursorInViewport(
                    root._trayContent())),
                // Unfiltered pointer, plus the per-owner event tally. The owner
                // that stopped speaking is the link where delivery broke.
                "rawPoint": root._lastRawPoint,
                "mapChurn": Number(root._mapChurn),
                "surfaceSized": root.surfaceSized,
                "windowSize": { "w": Math.round(root.width), "h": Math.round(root.height) },
                "windowPos": { "x": Math.round(root.x), "y": Math.round(root.y) },
                "regionCommits": Number(root._regionCommits),
                "surfaceActive": root.surfaceActive,
                "windowVisible": root.visible === true,
                // The region as the COMPOSITOR sees it. Region.item builds the
                // wl_surface input region from mapToScene, i.e. window
                // coordinates — NOT the viewport-local rect every other field
                // here reports. Comparing a viewport-local cursor against a
                // viewport-local rect can only ever agree, so "the region covers
                // the pointer" was never actually being tested. Both sides are
                // mapped to the window here, which is the only comparison that
                // means anything.
                "regionScene": root._sceneRect(popupInputRegion),
                "cursorScene": root._cursorInScene(root._trayContent()),
                "cursorInRegionScene": root._sceneCovers(root._trayContent()),
                "evPrimary": tc ? Number(tc._evPrimary) : -1,
                "evBand": tc ? Number(tc._evBand) : -1,
                "evPanel": tc ? Number(tc._evPanel) : -1,
                "firstPrimary": String(tc ? tc._evFirstPrimary : "none"),
                "firstBand": String(tc ? tc._evFirstBand : "none"),
                "firstPanel": String(tc ? tc._evFirstPanel : "none"),
            },
            "host": {
                "phase": root.open ? "open" : (root.surfaceActive ? "revealing" : "closed"),
                "surfaceActive": root.surfaceActive, "widgetHovered": root.widgetHovered,
                "popupHovered": root.popupHovered, "popupPainted": root.popupPainted,
                "partialRetract": root._retractingReveal,
                "revealProgress": Math.round(Number(popup.revealProgress) * 1000) / 1000,
                "canPresentIntent": root.canPresentIntent(root.currentIntent), "direction": root.direction,
                "windowVisible": root.visible, "windowRect": root._debugRect(root),
                "layer": Number(root.WlrLayershell.layer),
                "closeTimer": closeTimer.running, "clearTimer": clearIntentTimer.running,
            },
            "intent": root.intent ? {
                "widgetId": String(root.intent.widgetId || ""), "kind": String(root.intent.kind || ""),
                "actionKind": String(root.intent.actionKind || ""),
                "anchorX": Number(root.intent.anchorX),
            } : null,
            "container": { "rect": root._debugRect(popupContainer), "visible": popupContainer.visible },
            "popup": {
                "visible": popup.visible, "revealProgress": Number(popup.revealProgress),
                "sidebar": root._debugRect(popup.sidebarLayer),
                "content": root._debugRect(popup.contentLayer),
                "sidebarOpacity": Number(popup.sidebarLayer.opacity),
                "contentOpacity": Number(popup.contentLayer.opacity),
            },
            // The exchange, layer by layer. Every slot below is painted from
            // BarPopupMotion.panelPaint(); `faceWidth` is the one width that
            // intent lays itself out at, and `canvasWidth` is the input canvas the
            // slot reserves (a hit-test region, never a layout width). The live
            // `width` sits next to both so a layer sized from a number other than
            // its own face shows up as the pair disagreeing.
            "panels": {
                "identity": root._debugPanel(root._identityChild("popupIdentity"),
                        root.incomingFaceWidth),
                "identityOutgoing": root._debugPanel(
                    root._identityChild("popupIdentityOutgoing"),
                        root.outgoingFaceWidth),
                "actions": root._debugPanel(root._slotChild("popupActions"),
                        root.incomingFaceWidth, root.popupContentWidth),
                "actionsOutgoing": root._debugPanel(root._slotChild("popupActionsOutgoing"),
                        root.outgoingFaceWidth, root.popupContentWidth),
                "contextActions": root._debugPanel(root._slotChild("contextPopupActions"),
                        root.incomingFaceWidth, root.popupContentWidth),
                "contextActionsOutgoing": root._debugPanel(
                    root._slotChild("contextPopupActionsOutgoing"),
                        root.outgoingFaceWidth, root.popupContentWidth),
                "slot": root._debugRect(root._contentSlot()),
                // THE FRAME the two faces are cut by, and the seam they meet on.
                // Reported as the live item rect as well as the numbers it was
                // derived from, so "the geometry says adjacent" and "the pixels are
                // adjacent" can be compared instead of assumed. `progress` is the
                // slide clock; a frame width that disagrees with
                // from + (to - from) * progress is the bug this block exists to
                // expose.
                "window": root._debugRect(root._slotChild("popupExchangeWindow")),
                "exchange": {
                    "mounted": root.exchangeMounted,
                    "committed": root._exchangeCommitted,
                    "progress": Number(root.exchangeProgress),
                    "seam": Math.round(Number(root.exchangeGeometry.seam) * 10) / 10,
                    "faceWidth": Math.round(Number(root.exchangeFaceWidth) * 10) / 10,
                    "incomingX": Math.round(Number(root.exchangeGeometry.incomingX) * 10) / 10,
                    "outgoingX": Math.round(Number(root.exchangeGeometry.outgoingX) * 10) / 10,
                    "height": Math.round(Number(root.exchangeWindowHeight) * 10) / 10,
                    "fromHeight": Math.round(Number(root.exchangeFromHeight) * 10) / 10,
                    "endpoint": Math.round(Number(root._heightEndpoint) * 10) / 10,
                    "heightLag": Math.round(Number(root._heightLag) * 10) / 10,
                    "railHeight": Math.round(Number(root.exchangeRailHeight) * 10) / 10,
                    "railFrom": Math.round(Number(root.exchangeRailFrom) * 10) / 10,
                    "incomingContext": root.incomingContext,
                    "outgoingContext": root.outgoingContext,
                },
                // The interrupted-exchange frame, when one is being painted. This
                // is the block that answers the two questions the fix was
                // measured against: does the exchange START on the bounds the
                // pointer was looking at, and does the leaving face's visible
                // bound ever move away from the bar edge. `captured` is the
                // viewport intersection frozen at request time, `frame` the
                // intersection at the slide's current progress - frame.capture
                // equal to captured at progress 0 is the start equality.
                "interrupt": root._interruptHold ? {
                    "holding": root._interruptHold,
                    "framing": root._interruptFraming,
                    "reveal": Math.round(Number(root._interruptReveal) * 1000) / 1000,
                    "progress": Math.round(Number(root._interruptProgress) * 1000) / 1000,
                    "captured": {
                        "bodyTop": Math.round(root._interruptFromBodyTop * 10) / 10,
                        "bodyBottom": Math.round(root._interruptFromBodyBottom * 10) / 10,
                        "bandTop": Math.round(root._interruptFromBandTop * 10) / 10,
                        "bandBottom": Math.round(root._interruptFromBandBottom * 10) / 10,
                    },
                    "frame": {
                        "top": Math.round(root._interruptFrameTop * 10) / 10,
                        "bottom": Math.round(root._interruptFrameBottom * 10) / 10,
                        "bandTop": Math.round(root._interruptBandFrameTop * 10) / 10,
                        "bandBottom": Math.round(root._interruptBandFrameBottom * 10) / 10,
                    },
                    // The edge each face's rail and section share, and the
                    // section rect derived from it. A `seam` that differs from
                    // the role's painted rail edge is the tear this fix removes.
                    "seam": {
                        "incoming": Math.round(root._interruptIncomingRailEdge * 10) / 10,
                        "outgoing": Math.round(root._interruptOutgoingRailEdge * 10) / 10,
                        "incomingY": Math.round(root._interruptIncomingSection.y * 10) / 10,
                        "incomingH": Math.round(root._interruptIncomingSection.height * 10) / 10,
                        "outgoingY": Math.round(root._interruptOutgoingSection.y * 10) / 10,
                        "outgoingH": Math.round(root._interruptOutgoingSection.height * 10) / 10,
                    },
                    "rest": {
                        "bodyTop": Math.round(root._interruptRestBodyTop * 10) / 10,
                        "bodyBottom": Math.round(root._interruptRestBodyBottom * 10) / 10,
                        "bandTop": Math.round(root._interruptRestBandTop * 10) / 10,
                        "bandBottom": Math.round(root._interruptRestBandBottom * 10) / 10,
                    },
                } : null,
                // The role rects as they are on screen: the four bodies and both
                // rails, in the frame's coordinates. Reading them off the items
                // (not off the descriptors) is what lets a wrong face width or a
                // stale gate be seen rather than inferred.
                "roles": {
                    "identity": root._debugRect(root._identityChild("popupIdentity")),
                    "identityOutgoing": root._debugRect(
                        root._identityChild("popupIdentityOutgoing")),
                    "actions": root._debugRect(root._slotChild("popupActions")),
                    "actionsOutgoing": root._debugRect(root._slotChild("popupActionsOutgoing")),
                    "contextActions": root._debugRect(root._slotChild("contextPopupActions")),
                    "contextActionsOutgoing": root._debugRect(
                        root._slotChild("contextPopupActionsOutgoing")),
                },
                // Recomputed through the public width function, not read off the
                // incoming/outgoingPopupWidth properties, so a broken width
                // provider is caught rather than echoed.
                //
                // One frame has to hold one face per intent and one canvas:
                // reporting all four here is what makes "a second width answer"
                // visible instead of something to be reasoned about.
                "widths": {
                    "incoming": Number(root.popupWidthForIntent(
                        root.currentIntent, popupActions)),
                    "outgoing": Number(root.popupWidthForIntent(
                        root._transitionOutgoingIntent, popupActionsOutgoing)),
                    "kind": root.currentIntent ? String(root.currentIntent.kind || "") : "",
                "actionKind": root.currentIntent ? String(root.currentIntent.actionKind || "") : "",
                "incomingFace": Number(root.incomingFaceWidth),
                    "outgoingFace": Number(root.outgoingFaceWidth),
                    "canvas": Number(root.popupContentWidth),
                    "trayCanvas": Number(root.trayInputWidth),
                },
            },
        }
    }

    function debugLog(event, payload) {
        if (!root.debugEnabled)
            return
        var entry = Object.assign({ "event": event }, payload || ({}))
        // Build the payload OUTSIDE the guard: a ReferenceError or bad property
        // read inside debugSnapshot() must not take the whole diagnostic stream
        // down with it, because a silent stream looks exactly like "nothing
        // happened" — the failure this channel exists to disprove.
        var signature
        try {
            signature = JSON.stringify(entry)
        } catch (e) {
            signature = "{\"event\":\"" + event + "\",\"payloadError\":true}"
        }
        if (signature === root._lastDebugSignature)
            return
        root._lastDebugSignature = signature
        console.log("[afloat:PopupDebug]", signature)
        // Mirror to the settings cache: the popup half of the hover diagnostics
        // is otherwise only readable from the shell's stdout.
        Services.SettingsService.recordHoverSnapshot(signature)
    }

    function emitDebugSnapshot() {
        var snap
        try {
            snap = root.debugSnapshot()
        } catch (e) {
            // Report the failure instead of going quiet: an empty timeline is
            // indistinguishable from a healthy one where nothing changed.
            snap = { "error": "snapshot failed", "detail": String(e) }
        }
        root.debugLog("snapshot", snap)
    }

    // Poll only while diagnostics are enabled so no extra owner or timer runs live.
    Timer {
        id: debugPoll
        interval: 120
        repeat: true
        running: root.debugEnabled
        onTriggered: root.emitDebugSnapshot()
    }

    // TEMPORARY stall probe (diagnosing the tray-submenu stutter; remove once the
    // cause is settled). A QML timer that asks for 8ms can only be late if the
    // GUI thread was busy, so a gap well above one vsync is a measured stall -
    // and the state printed beside it says what was on screen at that moment.
    property real _stallProbeLast: 0
    property int _stallCount: 0
    Timer {
        interval: 8
        repeat: true
        running: root.debugEnabled
        onTriggered: {
            var now = Date.now()
            if (root._stallProbeLast > 0) {
                var gap = now - root._stallProbeLast
                if (gap >= 24) {
                    root._stallCount += 1
                    var tc = root._trayContent()
                    root.debugLog("frameStall", {
                        "gapMs": Math.round(gap), "n": root._stallCount,
                        "reveal": Math.round(Number(popup.revealProgress) * 1000) / 1000,
                        "slide": Math.round(Number(root.contentSlideProgress) * 1000) / 1000,
                        "submenu": tc ? Math.round(Number(tc.submenuProgress) * 1000) / 1000 : -1,
                        "submenuPhase": tc ? String(tc.submenuPhase) : "none",
                        "regionCommits": root._regionCommits,
                        "mapChurn": root._mapChurn,
                        "endpoint": Math.round(Number(root._heightEndpoint)),
                        "lag": Math.round(Number(root._heightLag) * 10) / 10,
                        "target": Math.round(root.targetWidth) + "x" + Math.round(root.targetHeight),
                        "display": Math.round(root.displayWidth) + "x" + Math.round(root.displayHeight),
                        "exchange": root.exchangeMounted,
                    })
                }
            }
            root._stallProbeLast = now
        }
    }

    onPopupHoveredChanged: {
        if (popupHoverWasActive && !popupHovered) {
            root.noteLeave("popup-surface")
            requestClose()
        } else if (popupHovered) {
            // The pointer is demonstrably back on the popup, so any deferred
            // close was a hand-off artefact and the debt is settled.
            root._regionLeaveBudget = 3
            root._departureInsideRegion = false
            root.resumeOpeningForHover()
        }
        popupHoverWasActive = popupHovered
    }

    onWidgetHoveredChanged: {
        if (root.widgetHoverWasSet && !root.widgetHovered && !root.popupHovered) {
            root.noteLeave("widget")
            root.retireUnrevealed()
        }
        root.widgetHoverWasSet = true
        if (root.widgetHovered)
            root.resumeOpeningForHover()
    }

    function updateIntent(intentObj) {
        if (!intentObj)
            return

        // A context menu holds the popup until it is explicitly dismissed (its
        // close button, or an action). Hovering something else must not take it
        // over: a tray icon under the pointer publishes a hover intent, and this
        // host is a single instance, so accepting it swapped the content out
        // from under the context menu while its body stayed mounted - the right
        // -click menu flashed beside the tray menu. It also revived a context
        // menu that was already closing, because updateIntent cancels a pending
        // close before anything else.
        //
        // A context menu may still be replaced by another context menu (a
        // right-click elsewhere on the bar), and an explicit dismissal clears
        // the intent, so this does not make it immortal.
        if (String(intentObj.kind || "hover") !== "context"
                && root.open && root.currentIntent
                && String(root.currentIntent.kind || "") === "context")
            return

        // A tray delegate re-publishes its intent when the strip moves under it,
        // and HoverHandler reports hovered for a frame after a fast crossing, so
        // the icon the pointer just left could otherwise swap the popup back
        // mid-slide. Tray owns that rule: republishHoveredAnchor only speaks for
        // the delegate that currently holds the hover. Deliberately NOT
        // re-guarded here - rejecting a differing delegateKey while an exchange
        // is committed also rejected the pointer legitimately landing on the
        // next icon, which is the normal fast switch, and made every hop feel
        // late.

        // A new intent revives the live host before replacement is evaluated.
        // This prevents a pending close from racing the single popup instance.
        cancelClose()
        // Arm the body tree here, and before anything below measures it: the
        // surface is sized from the bodies' implicit sizes, so a first open that
        // raced its own construction would map against an empty slot. This is
        // the only place an intent becomes current (open/surfaceActive are set
        // just below), so arming here also covers the later commits - the
        // exchange in commitExchange() and the reduced-motion swaps - which are
        // all downstream of this function. Latched: never cleared.
        root._popupBodiesArmed = true
        var isOpen = root.open && root.currentIntent
        // A close that already flipped open keeps the surface and both intents
        // alive until the exit cleanup runs: a new intent in that window must
        // revive the live popup (glide + slide) instead of reopening it.
        var isExiting = !root.open && root.surfaceActive && root.currentIntent !== null
        var isLive = isOpen || isExiting
        var isReplacement = isLive && !root.sameIntent(root.currentIntent, intentObj)
        if (!isLive) {
            root._reviving = false
            root.invalidateContentTransition()
            // Reopening onto the content already mounted: assigning a new object
            // re-enters every binding rooted at `currentIntent` for 43-63ms to
            // arrive at the values it already had (measured with a phase probe on an
            // isolated session, and unchanged by reusing the object, by keeping the
            // hint's rows mounted, and by keeping the body's inputs sticky - the
            // transition itself is the cost, not any one child).
            if (!root._sameContent(root.currentIntent, intentObj))
                root.currentIntent = intentObj
            root.applyIntentFields(intentObj)
            root.updateTargetGeometry(intentObj)
            // First reveal after the surface has been torn down, or the very
            // first one in a session: nothing has laid out yet, so targetY and
            // targetHeight are still the property defaults (0 and 1). The
            // surface maps against the input region built from them — a 260x50
            // strip at the top-left of the screen, nowhere near the popup — and
            // the pointer is gone before revealStartTimer corrects the target
            // up to 960ms later. That is the whole of "only the first time":
            // on every later open the content has already laid out and the
            // region is correct at map time. Home the display onto the target
            // before mapping, so the region is meaningful from the first frame.
            if (isExiting || !root._hasRevealed)
                root.rebaseGlide()
        } else if (isReplacement) {
            // intent = newest accepted for diagnostics; content stays on A
            // until the shared progress crosses the exchange threshold.
            root._reviving = isExiting
            root.applyIntentFields(intentObj)
            root.beginIntentReplacement(intentObj)
        } else {
            // Payload refreshes for the arriving panel keep the slide in flight.
            root._reviving = isExiting
            var resumeReveal = root._interruptHold && !root.exchangeMounted
            if (root.exchangeMounted && (!isExiting || root._interruptFraming))
                root.pendingIntent = null
            else
                root.invalidateContentTransition()
            if (resumeReveal && !isExiting)
                root.startReveal(1)
            root.currentIntent = intentObj
            root.applyIntentFields(intentObj)
            root.updateTargetGeometry(intentObj)
            // Reviving with the same intent: the retarget above stays parked
            // while closed, so home a frozen display directly.
            if (isExiting)
                root.rebaseGlide()
        }

        root.open = true
        root.surfaceActive = true
        clearIntentTimer.stop()
        root.debugLog("open", { "windowVisible": root.visible, "surfaceActive": true,
                                "direction": root.direction, "anchorX": root.anchorX })
    }

    function applyIntentFields(intentObj) {
        root.intent = intentObj
        var anchor = Number(intentObj.anchorX)
        if (isFinite(anchor) && anchor >= 0)
            root.anchorX = anchor
        var sw = Number(intentObj.screenWidth)
        if (isFinite(sw) && sw > 0)
            root.intentScreenWidth = sw
        var sh = Number(intentObj.screenHeight)
        if (isFinite(sh) && sh > 0)
            root.intentScreenHeight = sh
        var barHeight = Number(intentObj.effectiveBarHeight)
        if (isFinite(barHeight) && barHeight >= 0)
            root.intentBarHeight = barHeight
        var margin = Number(intentObj.floatingMargin)
        if (isFinite(margin) && margin >= 0)
            root.intentFloatingMargin = margin
        var pos = intentObj.barPosition !== undefined
                ? String(intentObj.barPosition).trim().toLowerCase() : ""
        if (pos === "top" || pos === "bottom")
            root.direction = BarHoverLogic.popupDirection(pos)
    }

    function invalidateContentTransition() {
        contentSlideMotion.stop()
        root._slideShortened = false
        root.transitionSerial += 1
        root.pendingIntent = null
        root._exchangeCommitted = false
        root._transitionOutgoingIntent = null
        root._deferredRebaseSerial = -1
        // An interrupted exchange owns per-role offsets and a frozen reveal; a
        // teardown that leaves either behind paints a frame that never resolves
        // (the held reveal never reaches 1) or clips a body to a frame nobody
        // re-anchors.
        root._interruptHold = false
    }

    // Displayed geometry is a pure function of the shared eased progress.
    // Every channel reads the same clock so X/Y/W/H never disagree on phase.
    function _snapshotStart() {
        root._startX = root.displayX
        root._startY = root.displayY
        root._startW = root.displayWidth
        root._startH = root.displayHeight
    }

    function _snapshotTarget() {
        root._targetSnapX = root.targetX
        root._targetSnapY = root.targetY
        root._targetSnapW = root.targetWidth
        root._targetSnapH = root.targetHeight
    }

    function _applyProgress() {
        root.displayX = root._startX + (root._targetSnapX - root._startX) * root.transitionProgress
        root.displayY = root._startY + (root._targetSnapY - root._startY) * root.transitionProgress
        root.displayWidth = root._startW + (root._targetSnapW - root._startW) * root.transitionProgress
        root.displayHeight = root._startH + (root._targetSnapH - root._startH) * root.transitionProgress
    }

    function startGlide() {
        root._snapshotStart()
        root._snapshotTarget()
        transitionMotion.stop()
        root.glideDuration = MotionTokens.reducedMotion ? 0 : MotionTokens.medium
        root.transitionProgress = 0
        root._applyProgress()
        transitionMotion.restart()
    }

    // Rebase without resetting progress: start = live display, target = new
    // goals, progress untouched. Continuity holds by construction.
    function rebaseGlide() {
        // The exchange owns display* while its slide runs: rebasing the glide
        // here would apply the newly measured target on a progress the slide has
        // not reached, so rows arriving mid-slide would snap the panel ahead of
        // its own content. Re-lerp on the slide's progress instead.
        if (root.exchangeSlideOwnsGeometry) {
            root.applyExchangeProgress()
            return
        }
        root._snapshotStart()
        root._snapshotTarget()
        root._applyProgress()
        if (root.transitionProgress >= 0.999) {
            var dx = Math.abs(root.displayX - root.targetX)
            var dy = Math.abs(root.displayY - root.targetY)
            var dw = Math.abs(root.displayWidth - root.targetWidth)
            var dh = Math.abs(root.displayHeight - root.targetHeight)
            if (dx > 0.5 || dy > 0.5 || dw > 0.5 || dh > 0.5) {
                transitionMotion.stop()
                root.transitionProgress = 0
                root._snapshotStart()
                root._snapshotTarget()
                root._applyProgress()
                transitionMotion.restart()
            }
        } else if (!transitionMotion.running) {
            transitionMotion.restart()
        }
    }

    function commitExchange(serial) {
        if (serial !== root.transitionSerial || !root.pendingIntent || !root.open)
            return
        if (root._exchangeCommitted)
            return
        // The trigger can lose hover during the pre-commit hold.
        if (!root.canPresentIntent(root.pendingIntent)) {
            root.debugLog("commit-dropped", {
                "face": root.popupFaceKind(root.pendingIntent),
                "widgetHovered": root.widgetHovered, "popupHovered": root.popupHovered })
            root.cancelPendingHover()
            return
        }
        // Latch the panel that is STILL on screen before anything moves: its
        // height and its rail height are the exchange's "from" dimensions. The
        // outgoing body cannot be measured through its intent - `measuredContentHeight()`
        // reads the two live body slots, which are the incoming ones by the end
        // of this function - and re-deriving it would hand the exchange a number
        // the user never saw.
        root._exchangeFromHeight = root._contentWindowHeight()
        // The band the exchange starts from is the one that is PAINTED, which an
        // interrupted exchange measured off the rail rather than read from the
        // arriving intent (the two differ for a body-only face).
        root._exchangeFromRailHeight = root._interruptHold
                ? root._interruptBandHeight : root.identityHeight
        // Any residual an outgoing batch left behind is part of that rect: it was
        // latched above, through the slot's rendered height, and must not be
        // added a second time from the incoming side.
        root.settleHeightLag()
        // The rect that is on screen, latched before anything below mutates
        // `currentIntent`: the first rendered frame of the exchange has to be the
        // frame the user already had.
        root._exchangeFromDisplayX = root.displayX
        root._exchangeFromDisplayY = root.displayY
        root._exchangeFromDisplayW = root.displayWidth
        root._exchangeFromDisplayH = root.displayHeight
        // Layout notifications from the arriving body can run during the swap.
        // Start at the captured frame before those notifications retarget it.
        root.contentSlideProgress = 0
        // Outgoing intent FIRST, then the commit flag: every intermediate state
        // below keeps the old panel painted somewhere inside the frame (as the
        // outgoing face until `currentIntent` moves, as the incoming one after),
        // so no binding evaluation in between can produce a frame with nothing
        // in it.
        root._transitionOutgoingIntent = root.currentIntent
        root._exchangeCommitted = true
        // Slide direction follows the pointer: moving right brings the new
        // content in from the right edge; moving left mirrors the track.
        var fromX = root.currentIntent ? Number(root.currentIntent.anchorX) : 0
        var toX = Number(root.pendingIntent.anchorX)
        root.contentSlideSign = isFinite(fromX) && isFinite(toX) && toX < fromX ? -1 : 1
        root.currentIntent = root.pendingIntent
        root.pendingIntent = null
        // Nothing else has to be frozen here any more: the seam, the frame width
        // and the height interpolation all read the two intents' own faces and
        // the latched heights (see exchangeGeometry), so the morphing shell
        // width cannot jitter the sliding layers and no distance needs a copy of
        // its own.
        // The arriving intent's targets are committed ONCE, here - a discrete
        // geometry commit, so the layer-shell region and the surface rect are
        // not re-committed per frame - and the slide clock then renders the
        // frame from the latched visible rect to those targets.
        root.computeAndCommitTargets(root.currentIntent)
        // Freeze the geometry glide on that same frame. Assigning
        // transitionProgress = 1 runs _applyProgress(), so the snapshot pair is
        // collapsed onto the visible rect first and the assignment is a no-op
        // rather than an immediate jump to the targets committed above.
        transitionMotion.stop()
        root._startX = root.displayX
        root._startY = root.displayY
        root._startW = root.displayWidth
        root._startH = root.displayHeight
        root._targetSnapX = root.displayX
        root._targetSnapY = root.displayY
        root._targetSnapW = root.displayWidth
        root._targetSnapH = root.displayHeight
        root.transitionProgress = 1
        // A queued retarget may have shortened this animation; the exchange's
        // own slide always runs the full token, and the new leg starts unshortened.
        root._slideShortened = false
        contentSlideMotion.duration = root.handoffDuration
        if (MotionTokens.reducedMotion) {
            root.contentSlideProgress = 1
            root.settleContentSlide()
        } else {
            root.applyExchangeProgress()
            contentSlideMotion.restart()
        }
        var captured = serial
        Qt.callLater(function() { root.remeasureAndRebase(captured) })
    }

    // Finish the visible handoff before starting the latest queued replacement.
    function settleContentSlide() {
        if (!root.exchangeMounted || root._interruptFraming
                && (!root.open || root._interruptExitShift !== 0))
            return
        var next = root.pendingIntent
        root._transitionOutgoingIntent = null
        root.pendingIntent = null
        if (root._interruptHold) {
            // Every placement above converges on the arriving face's own resting
            // rect at progress 1, so the reveal can be handed back exactly as
            // the compensations drop: one discrete write, same pixels. Without
            // this the surface would keep a frozen fraction and every later
            // reveal (the exit, the next open) would start from the wrong place.
            root._interruptHold = false
            if (root.open) {
                revealMotion.stop()
                popup.revealProgress = 1
                root.debugLog("interrupt-settle", {
                    "reveal": Number(popup.revealProgress),
                    "next": next ? String(next.actionKind || "") : "" })
                if (root._deferredRebaseSerial >= 0) {
                    var deferred = root._deferredRebaseSerial
                    root._deferredRebaseSerial = -1
                    root.remeasureAndRebase(deferred)
                } else {
                    root.retargetGeometry(root.currentIntent)
                }
            }
        }
        if (root.open && root.canPresentIntent(next))
            root.beginIntentReplacement(next)
    }

    function remeasureAndRebase(serial) {
        if (serial !== root.transitionSerial || !root.open)
            return
        if (!root.currentIntent)
            return
        // Replacement during a fresh-open reveal flight must not fight the
        // reveal: position glide already runs, height rebase waits for settle.
        if (popup.revealProgress > 0.01 && popup.revealProgress < 0.99) {
            root._deferredRebaseSerial = serial
            return
        }
        root._deferredRebaseSerial = -1
        root.computeAndCommitTargets(root.currentIntent)
        root.rebaseGlide()
    }

    function handleTransitionProgress() {
        root._applyProgress()
        if (!root._exchangeCommitted && root.pendingIntent
                && root.transitionProgress >= root.exchangeThreshold) {
            root.commitExchange(root.transitionSerial)
        }
    }

    function beginIntentReplacement(intentObj) {
        // At zero reveal the popup paints nothing. Hand readiness to the new
        // intent immediately, before it can mount the hidden body as outgoing.
        if (root.open && popup.revealProgress === 0) {
            revealMotion.stop()
            root.invalidateContentTransition()
            root.currentIntent = intentObj
            root.updateTargetGeometry(intentObj, true)
            if (MotionTokens.reducedMotion) {
                revealStartTimer.stop()
                root.startReveal(1)
            } else if (root.surfaceActive) {
                // The wait belongs to the intent that is arriving now: a tray
                // replacing a clock has to be counted, and a tray that was still
                // waiting must not hand its count to its successor.
                revealStartTimer.resetTrayWait()
                revealStartTimer.restart()
            }
            root.debugLog("replace-hidden", { "face": root.popupFaceKind(intentObj),
                "h": Math.round(root.targetHeight),
                "progress": Number(popup.revealProgress) })
            return
        }
        root.pendingIntent = intentObj
        if (root.exchangeMounted && !MotionTokens.reducedMotion) {
            // Keep two faces mounted and finish this leg before using the latest target.
            var remaining = Math.max(0, 1 - Number(root.contentSlideProgress))
            if (remaining <= 0.001) {
                contentSlideMotion.stop()
                root.contentSlideProgress = 1
                root.settleContentSlide()
            } else if (!root._slideShortened) {
                // Shorten the leaving leg ONCE, as a continuation of the curve it
                // interrupts (see BarPopupMotion.shortenedSlide): the leg keeps
                // the outgoing slope at the retarget frame and ends at rest.
                var atSlide = Number(root.contentSlideProgress)
                var shortened = BarPopupMotion.shortenedSlide(atSlide,
                    root.handoffDuration, MotionTokens.fast)
                contentSlideMotion.stop()
                root._slideShortened = true
                root._slideShortRatio = shortened.ratio
                contentSlideMotion.duration = shortened.duration
                // From the current value (the animation has no fixed `from`),
                // so the retarget continues the visible frame instead of
                // restarting the seam at the old panel's edge.
                contentSlideMotion.restart()
                root.debugLog("slide-shortened", {
                    "slide": Math.round(atSlide * 1000) / 1000,
                    "duration": shortened.duration })
            }
            return
        }
        // Freeze the half-revealed frame the replacement lands on before
        // anything can advance or reverse it (see captureInterruptedExchange).
        root.captureInterruptedExchange()
        root.transitionSerial += 1
        root._exchangeCommitted = false
        root._transitionOutgoingIntent = null
        root._deferredRebaseSerial = -1
        if (MotionTokens.reducedMotion) {
            // Reduced motion: commit newest immediately, assign final geometry.
            root.currentIntent = root.pendingIntent
            root.pendingIntent = null
            root._exchangeCommitted = true
            root._transitionOutgoingIntent = null
            contentSlideMotion.stop()
            root.contentSlideProgress = 1
            root.computeAndCommitTargets(root.currentIntent)
            transitionMotion.stop()
            root.displayX = root.targetX
            root.displayY = root.targetY
            root.displayWidth = root.targetWidth
            root.displayHeight = root.targetHeight
            root._snapshotStart()
            root._snapshotTarget()
            root.transitionProgress = 1
            return
        }
        // Hold the current rectangle until the next face takes over.
        root._startX = root.displayX
        root._startY = root.displayY
        root._startW = root.displayWidth
        root._startH = root.displayHeight
        root._targetSnapX = root.displayX
        root._targetSnapY = root.displayY
        root._targetSnapW = root.displayWidth
        root._targetSnapH = root.displayHeight
        root.commitRevealDistance()
        if (!root._interruptHold && popup.revealProgress >= 0.999) {
            transitionMotion.stop()
            root.scheduleExchangeCommit()
            return
        }
        // A partial reveal keeps its captured frame through the pre-commit hold.
        root.glideDuration = MotionTokens.reducedMotion ? 0 : MotionTokens.fast
        transitionMotion.stop()
        root.transitionProgress = 0
        root._applyProgress()
        transitionMotion.restart()
    }

    function scheduleExchangeCommit() {
        var serial = root.transitionSerial
        Qt.callLater(function() {
            if (serial !== root.transitionSerial)
                return
            if (root.pendingIntent && root.open)
                root.commitExchange(serial)
            else if (!transitionMotion.running)
                root.transitionProgress = 1
        })
    }

    function applyPendingIntent(serial) {
        // Legacy next-tick entry kept for harness compatibility: route stale
        // serials through the serial guard, live ones through the exchange.
        if (serial !== root.transitionSerial || !root.pendingIntent)
            return
        if (!root.open)
            return
        if (MotionTokens.reducedMotion) {
            root.currentIntent = root.pendingIntent
            root.pendingIntent = null
            root._exchangeCommitted = true
            root._transitionOutgoingIntent = null
            contentSlideMotion.stop()
            root.contentSlideProgress = 1
            root.computeAndCommitTargets(root.currentIntent)
            transitionMotion.stop()
            root.displayX = root.targetX
            root.displayY = root.targetY
            root.displayWidth = root.targetWidth
            root.displayHeight = root.targetHeight
            root._snapshotStart()
            root._snapshotTarget()
            root.transitionProgress = 1
            return
        }
        root.commitExchange(serial)
    }

    function sameIntent(left, right) {
        if (!left || !right)
            return false
        return String(left.widgetId || "") === String(right.widgetId || "")
            && String(left.instanceKey || "") === String(right.instanceKey || "")
            && String(left.kind || "hover") === String(right.kind || "hover")
            && String(left.actionKind || "") === String(right.actionKind || "")
            // Tray delegates share the widget identity; the per-icon key
            // decides whether the popup glides or stays live in place.
            && String(left.delegateKey || "") === String(right.delegateKey || "")
    }

    // Same identity AND the same published content version. The hint's own service
    // bumps `hintVersion` only when the snapshot actually changed, so this compares
    // two numbers instead of the snapshot.
    function _sameContent(left, right) {
        if (!root.sameIntent(left, right))
            return false
        var a = left && left.payload ? left.payload.hintVersion : undefined
        var b = right && right.payload ? right.payload.hintVersion : undefined
        if (a === undefined || b === undefined)
            return false
        return Number(a) === Number(b)
    }

    function _intentNumber(intentObj, fieldName, fallback, minimum) {
        var value = Number(intentObj && intentObj[fieldName])
        return isFinite(value) && value >= minimum ? value : fallback
    }

    function anchorXForIntent(intentObj) {
        return _intentNumber(intentObj, "anchorX", root.anchorX, 0)
    }

    function activeScreenWidthForIntent(intentObj) {
        return _intentNumber(intentObj, "screenWidth", root.activeScreenWidth, 1)
    }

    function directionForIntent(intentObj) {
        var position = intentObj && intentObj.barPosition !== undefined
                ? String(intentObj.barPosition).trim().toLowerCase() : ""
        return position === "top" || position === "bottom"
                ? BarHoverLogic.popupDirection(position) : root.direction
    }

    function barHeightForIntent(intentObj) {
        return _intentNumber(intentObj, "effectiveBarHeight", root.activeBarHeight, 0)
    }

    function floatingMarginForIntent(intentObj) {
        return _intentNumber(intentObj, "floatingMargin", root.activeFloatingMargin, 0)
    }

    function screenHeightForIntent(intentObj) {
        return _intentNumber(intentObj, "screenHeight", root.activeScreenHeight, 1)
    }

    // Which row of the width table an intent paints. The context menu is named
    // by its own `kind`; every other intent by the action body it mounts.
    function popupFaceKind(intentObj) {
        if (!intentObj)
            return ""
        if (String(intentObj.kind || "") === "context")
            return "context"
        return String(intentObj.actionKind || "")
    }

    // Face width per intent, resolved through the shared table so there is one
    // answer to "how wide is this panel" for every layout width below.
    //
    // The hint takes the matching actions' natural width rather than a number
    // from this file: its column count follows how many workspaces have windows,
    // and a second copy of the width here could not follow the panel narrowing
    // when a neighbour workspace ran empty - leaving a band of transparent input
    // region beside a narrower panel.
    function popupWidthForIntent(intentObj, actions) {
        return BarPopupMotion.panelFaceWidth(root.popupFaceKind(intentObj),
                actions ? Number(actions.implicitWidth) : 0)
    }

    // Each layer is asked for its OWN face, because a window hint's two layers
    // can differ: the incoming body has already committed to a new set of
    // columns while the outgoing one is still painting the old.
    readonly property real incomingPopupWidth: popupWidthForIntent(root.currentIntent, popupActions)
    readonly property real outgoingPopupWidth: popupWidthForIntent(
        root._transitionOutgoingIntent, popupActionsOutgoing)

    // The width of the panel the user is looking at: the incoming intent's own
    // face, not the wider of the two bodies. Everything that lays out inside the
    // popup - the identity slot and the rails in it, the section surface under
    // the rows, the content slot's clip - reads one of these two and nothing
    // else, so the rail cannot be sized from a different number than the rows it
    // heads.
    //
    // During a slide the panel is the incoming one, so a media(420) -> tray(260)
    // hop has to bound the frame at 260 once the incoming face has arrived; the
    // outgoing body is wider in that case and is cut by the frame edge on its
    // way out - that is what a carousel does. Where the frame is during the
    // slide is the seam's business (exchangeGeometry), not this pair's.
    readonly property real incomingFaceWidth: root.incomingPopupWidth
    readonly property real outgoingFaceWidth: root.outgoingPopupWidth

    // ONE PREDICATE PER FACE, shared by every slot and by the snapshot. The four
    // bodies used to gate themselves with four copies of
    // `kind !== "context"` / `actionKind === "context"`, and the outgoing
    // context body's copy was inverted: it painted the context menu for a
    // leaving tray or hint (the payload it was handed is a tray's) and hid the
    // context menu that was really leaving. Both faces now answer the same
    // question the same way.
    readonly property bool incomingContext: !!root.currentIntent
            && String(root.currentIntent.kind || "") === "context"
    readonly property bool outgoingContext: !!root._transitionOutgoingIntent
            && String(root._transitionOutgoingIntent.kind || "") === "context"

    // The union of both faces: a CANVAS and geometry number only, never a layout
    // width. It exists so the wider of two sliding bodies is not squeezed before
    // it leaves, and its whole job is to be wider than the face that is painting.
    readonly property real popupSlotWidth: Math.max(root.incomingPopupWidth, root.outgoingPopupWidth)
    // Reserve the complete tray input canvas from the first tray frame, derived
    // explicitly from the face that is painting: the second-level band is one
    // face plus its allowance. Deriving it from the union instead kept the canvas
    // as wide as a body that was already leaving, so a media(420) -> tray(260)
    // hop reserved a band beside a panel that no longer painted it.
    readonly property real trayInputWidth: root.incomingFaceWidth
        + (popupActions && popupActions.trayMenuContent
            ? Number(popupActions.trayMenuContent.primaryMenuWidth) : 244)
    // The tray's painted face is the table's tray row, and the canvas below
    // stops at that face even though it reserves a second-level band, so the
    // canvas is a hit-test region and not a paint region.
    readonly property real popupContentWidth: root.currentIntent
        && String(root.currentIntent.actionKind || "") === "tray"
        ? Math.max(root.popupSlotWidth, root.trayInputWidth, root.targetWidth)
        : root.popupSlotWidth

    // True exactly while the exchange's frame must clip instead of the resting
    // canvas. The content slot itself is now always the input canvas (the tray's
    // second-level band is hit-tested from it), and the clip that cuts a leaving
    // face is the exchange window inside it - see popupExchangeWindow.
    //
    // Nothing here is keyed off `_exchangeCommitted` alone:
    //
    //  * A stale body is still mounted. `settleContentSlide()` clears
    //    `_transitionOutgoingIntent` only after the slide, so between the mount
    //    and that clear the outgoing layer is painted at a partial offset with
    //    rows that have not arrived - empty cards.
    //  * A replacement is pending. `beginIntentReplacement()` resets
    //    `_exchangeCommitted` on the very frame the new intent lands, and it
    //    deliberately leaves `_transitionOutgoingIntent` mounted until the
    //    commit. Gating on `_exchangeCommitted` released the clip there, and a
    //    fast sweep between two adjacent tray icons is exactly the hop that
    //    lands inside that window.
    //  * A slide is in flight, on either body.
    //
    // The pending clause is the one a fast tray-to-tray hop needs: it is the
    // only window where `_exchangeCommitted` is false while a stale body exists.
    readonly property bool contentBodiesDisplaced: BarPopupMotion.contentBodiesDisplaced(
            root._transitionOutgoingIntent !== null, root.pendingIntent,
            root._exchangeCommitted, root.contentSlideProgress)

    // Pure: read from the content slot's implicitHeight BINDING, so it must not
    // write state. Writing from here re-enters the binding, which restarts the
    // geometry glide and leaves transitionProgress short of 1.
    function measuredContentHeight(intentObj) {
        if (!intentObj)
            return 0
        // The bodies are null until the first intent has armed the loader, so
        // this reports no measurement instead of throwing on the way there - the
        // holder below is what keeps the slot usable in that window.
        var body = String(intentObj.kind || "") === "context"
                ? contextPopupActions : popupActions
        return body ? (Number(body.implicitHeight) || 0) : 0
    }

    // A body whose rows have not arrived yet measures 0 - a tray menu awaits an
    // async DBus fetch, a context menu's own column only exists once it is on
    // screen. Collapsing the slot to 1px in that window let the body go on
    // painting its full height OUTSIDE its own clip, which is the whole menu
    // appearing under or beside the panel for a frame. Hold the last real height
    // until a measured one arrives instead; only a genuinely empty host uses 1.
    function popupHeightForIntent(intentObj) {
        var height = root.measuredContentHeight(intentObj)
        if (height > 0)
            return height
        return root._lastMeasuredHeight > 0 ? root._lastMeasuredHeight : 1
    }

    function noteMeasuredHeight() {
        var height = root.measuredContentHeight(root.currentIntent)
        if (height > 0)
            root._lastMeasuredHeight = height
    }

    function targetGeometryFor(intentObj, width, height) {
        var left = BarHoverLogic.clampAnchor(anchorXForIntent(intentObj) - width / 2,
                width, activeScreenWidthForIntent(intentObj), 8)
        var top = directionForIntent(intentObj) === "down"
                ? barHeightForIntent(intentObj) + floatingMarginForIntent(intentObj)
                : Math.max(0, screenHeightForIntent(intentObj) - barHeightForIntent(intentObj)
                    - floatingMarginForIntent(intentObj) - height)
        return { x: left, y: top, width: width, height: height }
    }

    // How much input region to reserve for a tray submenu that has not been
    // summoned yet.
    //
    // The tray is the only intent that can grow sideways, and the region has to
    // cover that growth from the moment the popup opens. Growing it on summon
    // re-commits set_input_region at the exact instant the pointer is
    // travelling toward the second level, and the compositor re-evaluates
    // pointer focus on that commit — measured: on the first open of a session
    // the region went 260 -> 504 at progress 0.082 and the pointer was taken
    // away, with the panel visible and inert. On every later open the target
    // was already wide, no commit landed mid-traverse, and the submenu worked
    // (92 band events, highlight on). Hence: reserve up front.
    //
    // Cost: while a tray menu is open, the strip to its right claims input even
    // with no submenu shown. That strip is exactly where the submenu appears, so
    // nothing is lost in practice — but a click there no longer reaches the
    // desktop, which is the trade this makes.
    function _submenuAllowance(intentObj, trayContent) {
        if (!trayContent || !intentObj)
            return 0
        if (String(intentObj.actionKind || "") !== "tray")
            return 0
        // The band spans the primary's width plus the panel, so reserving the
        // band is what actually keeps the pointer inside the region.
        var band = trayContent.submenuColumn
        if (!band || !isFinite(Number(band.width)) || Number(band.width) <= 0)
            return 0
        return Number(band.width)
    }

    function computeAndCommitTargets(intentObj) {
        // A body can finish measuring without the slot's own height changing, so
        // latch here as well; every geometry commit already runs off the binding.
        root.noteMeasuredHeight()
        var trayContent = popupActions ? popupActions.trayMenuContent : null
        var trayExtraWidth = trayContent ? Number(trayContent.extraWidth) : 0
        var displayedIntent = root.currentIntent || intentObj
        var isTrayIntent = displayedIntent
            && String(displayedIntent.actionKind || "") === "tray"
        var baseWidth = root.incomingFaceWidth
        var width = baseWidth
        if (isTrayIntent && isFinite(trayExtraWidth) && trayExtraWidth > 0)
            width = baseWidth + trayExtraWidth
        // Reads the animated rail height, not a 48 floor: a body-only intent has to
        // measure 0 here or the layer-shell surface would keep a 48px band the
        // content no longer paints into, clipping the panel's top.
        var bodyHeight = popupHeightForIntent(displayedIntent)
        var height = root.identityHeight + bodyHeight + 1
        if (!isFinite(width) || width < 0)
            width = 240
        if (!isFinite(height) || height < 1)
            height = 1
        // Keep the primary column anchored; expand only to the right so the
        // root list never shifts when the second level appears. At the
        // screen edge right-expansion would shove the primary left, so flip
        // the submenu left and expand the container left instead.
        var baseGeometry = targetGeometryFor(intentObj, baseWidth, height)
        var geometry = targetGeometryFor(intentObj, width, height)
        if (isFinite(trayExtraWidth) && trayExtraWidth > 0 && isTrayIntent) {
            var maxLeft = root.activeScreenWidth - width - 8
            if (maxLeft < 8) maxLeft = 8
            var rightX = Math.min(baseGeometry.x, maxLeft)
            if (rightX < baseGeometry.x - 0.5) {
                root.submenuFlipped = true
                root.flipBaseX = baseGeometry.x
                if (trayContent) trayContent.submenuFlipped = true
                geometry.x = Math.max(baseGeometry.x - trayExtraWidth, 8)
            } else {
                root.submenuFlipped = false
                if (trayContent) trayContent.submenuFlipped = false
                geometry.x = rightX
            }
            if (geometry.x < 8) geometry.x = 8
        } else if (!isTrayIntent) {
            root.submenuFlipped = false
            if (trayContent) trayContent.submenuFlipped = false
        } else if (root.submenuFlipped && Math.abs(root.displayX - root.flipBaseX) < 1) {
            root.submenuFlipped = false
            if (trayContent) trayContent.submenuFlipped = false
        }
        root.targetWidth = geometry.width
        root.targetHeight = geometry.height
        // Target X/Y are owned here: geometry.x already carries the tray
        // flip/right-expansion pinning. retargetGeometry must not recompute
        // them from the full width (that re-centers and undoes the pin).
        root.targetX = geometry.x
        root.targetY = geometry.y
        // Latch the region with the target it belongs to, in one assignment.
        root.regionRect = {
            "x": geometry.x,
            "y": geometry.y - root._viewportY(),
            "width": geometry.width + root._submenuAllowance(displayedIntent, trayContent),
            "height": geometry.height,
        }
        root.setHeightEndpoint(bodyHeight,
                isTrayIntent && trayContent ? Number(trayContent.rawColumnHeight) : -1)
        root.commitRevealDistance()
    }

    function updateTargetGeometry(intentObj, immediate) {
        root.computeAndCommitTargets(intentObj)
        // A closed host with nothing on screen homes the display onto its target
        // (`updateIntent` relies on it before the first map). A closed host that
        // is still painting its EXIT is the opposite case: `open` is already
        // false while the reveal, and possibly an exchange slide, still own the
        // pixels, and the forced `immediate` assigned displayX/Y/W/H = the final
        // rect for one frame - a late row measurement or a tray submenu
        // retracting its extraWidth then flicked the panel to the geometry it was
        // animating towards and back on the next slide frame. `surfaceActive` is
        // what tells the two apart.
        root.retargetGeometry(intentObj,
            immediate === true || (!root.open && !root.surfaceActive))
    }

    // A width that changed on its own is retargeted one event-loop turn later.
    //
    // `popupContentWidth` reads `targetWidth` (the tray branch reserves the
    // surface's own width), and this handler is what writes `targetWidth` - so a
    // synchronous retarget re-enters the very binding whose change notification
    // is running. Qt reports "Binding loop detected for property
    // popupContentWidth" and drops that binding, which leaves the tray input
    // canvas at a stale width for the rest of the popup's life. Deferring the
    // write breaks the cycle without changing what is measured.
    property bool _widthRetargetQueued: false

    function scheduleWidthRetarget() {
        if (root._widthRetargetQueued)
            return
        // A queued retarget that lands after the close would take the
        // `!root.open` branch inside retargetGeometry and assign displayX /
        // displayWidth outright, snapping the panel horizontally while it is
        // still animating out.
        if (!root.open)
            return
        root._widthRetargetQueued = true
        Qt.callLater(function() {
            root._widthRetargetQueued = false
            root.updateTargetGeometry(root.currentIntent)
        })
    }

    function commitRevealDistance() {
        var needed = Math.max(root.targetHeight, root.displayHeight, 1)
        if (popup.revealProgress < 0.01)
            root.revealDistance = needed
        else if (popup.revealProgress > 0.99)
            root.revealDistance = Math.max(root.revealDistance, needed)
    }

    // A tray row batch can change the measured endpoint mid-slide. Offset
    // exactly the contribution of that change to the current frame, then ease
    // the offset to zero. A submenu can resize without changing the row column
    // and keeps its own timing.
    function setHeightEndpoint(height, trayColumnHeight) {
        var next = Number(height)
        if (!isFinite(next) || next <= 0)
            return
        var previous = root._heightEndpoint
        // Rows arriving in one batch: the tray column moved since the last height
        // this host took up. A non-tray face reports none (-1) and is never
        // smoothed - its owner animates it.
        var batch = trayColumnHeight >= 0 && trayColumnHeight !== root._trayColumnHeight
        root._heightEndpoint = next
        if (previous <= 0) {
            // Nothing to interpolate from yet: latch, and take this column as the
            // batch baseline.
            root._trayColumnHeight = trayColumnHeight
            return
        }
        if (Math.abs(next - previous) < 0.5)
            return
        root._trayColumnHeight = trayColumnHeight
        if (!batch || MotionTokens.reducedMotion || popup.revealProgress === 0)
            return
        heightLagMotion.stop()
        root._heightLag -= (next - previous) * root.heightProgress
        heightLagMotion.restart()
    }

    // Drop the residual: a path that assigns the frame outright (the reveal
    // start, a reduced-motion swap, an exchange's own commit) must not leave the
    // clip one motion behind the rect it was committed with.
    function settleHeightLag() {
        heightLagMotion.stop()
        root._heightLag = 0
    }

    function clearHeightEndpoint() {
        root.settleHeightLag()
        root._heightEndpoint = 0
        root._trayColumnHeight = -1
    }

    function retargetGeometry(intentObj, immediate) {
        // Closed host owns no motion: targets may refresh, but starting or
        // resuming a glide while exiting would fight the exit reveal.
        if (!root.open && !immediate)
            return
        // Single shared progress driver: display* is only written by the
        // progress function (or the immediate/reduced-motion direct assign).
        // Late arrivals during the reveal rebase instead of waiting for
        // settle: on a settled glide this snaps display to the new target
        // (nothing else is travelling), on a running glide it keeps the
        // current progress so the remaining curve covers the corrected
        // distance without a bounce. Either way the shell has settled by
        // the time the reveal completes, instead of starting a second
        // motion after full expansion.
        if (!immediate && !MotionTokens.reducedMotion
                && popup.revealProgress > 0.01 && popup.revealProgress < 0.99
                && !root.pendingIntent && root.transitionProgress >= 0.999) {
            // The reveal is painting the frame right now, so a target that moved
            // while it travels has to ARRIVE, not be assigned. `rebaseGlide()` at
            // a settled progress 1 writes display* = the new target outright -
            // "nothing else is travelling", except the reveal is: a tray submenu
            // stepping `extraWidth` from 0 to its surface width mid-expansion
            // measured as a single-frame 224px jump of the whole frame (260 ->
            // 484 at reveal 0.525), which is the stutter seen when the pointer
            // sweeps a row that opens a second level. (Once the arrival has
            // landed, `rp >= 0.99` falls through to `startGlide()` below, so the
            // settled submenu keeps its existing `medium` widening.)
            if (!root._interruptHold
                    && (Math.abs(root.displayWidth - root.targetWidth) > 0.5
                    || Math.abs(root.displayHeight - root.targetHeight) > 0.5
                    || Math.abs(root.displayX - root.targetX) > 0.5
                    || Math.abs(root.displayY - root.targetY) > 0.5)) {
                // Spread the correction over the arrival's own span, not
                // `medium`: 160ms OutQuint puts 41% of a 224px step into its
                // first frame (92px), which is only a smaller pop. At
                // `settingsSlide` the first frame is 13% (30px, measured) and the
                // widening still finishes while the panel is still growing, so
                // the two read as one gesture.
                transitionMotion.stop()
                root._snapshotStart()
                root._snapshotTarget()
                root.glideDuration = MotionTokens.reducedMotion
                        ? 0 : MotionTokens.settingsSlide
                root.transitionProgress = 0
                root._applyProgress()
                transitionMotion.restart()
                return
            }
            root.rebaseGlide()
            return
        }
        if (immediate || MotionTokens.reducedMotion) {
            transitionMotion.stop()
            // This branch assigns the frame outright, so the clip has to follow
            // the committed rect in the same frame.
            root.settleHeightLag()
            root.displayX = root.targetX
            root.displayY = root.targetY
            root.displayWidth = root.targetWidth
            root.displayHeight = root.targetHeight
            root._snapshotStart()
            root._snapshotTarget()
            root.transitionProgress = 1
            return
        }
        // The exchange owns the rendered frame while its slide runs: refresh the
        // targets above, then re-lerp onto the slide's own progress. Snapping or
        // rebasing here would let a row that measured late pull the panel ahead
        // of the content it is presenting.
        if (root.exchangeSlideOwnsGeometry) {
            root.applyExchangeProgress()
            return
        }
        // Replacement glide active (pending pre-exchange, or post-exchange
        // still travelling): rebase from live display, keep progress.
        if (root.pendingIntent || (root._exchangeCommitted && root.transitionProgress < 0.999)) {
            root.rebaseGlide()
            return
        }
        // Settled host, no exchange in flight: this retarget came from the
        // content measuring itself, and the content is ALREADY animating on its
        // own clock (a menu page's height, a tray's rows arriving, a submenu's
        // width). Starting a fresh glide here restarted the progress from 0 on
        // every frame the content grew, so the panel stood at its old height for
        // the whole growth and only caught up once the content stopped - the
        // panel and its content visibly desynchronised. Follow the measurement
        // instead: one motion, the content's own, with the panel glued to it.
        if (root.transitionProgress >= 0.999) {
            transitionMotion.stop()
            root.displayX = root.targetX
            root.displayY = root.targetY
            root.displayWidth = root.targetWidth
            root.displayHeight = root.targetHeight
            root._snapshotStart()
            root._snapshotTarget()
            root.transitionProgress = 1
            return
        }
        root.startGlide()
    }

    function showIntent(intentObj) {
        updateIntent(intentObj)
    }

    function cancelPendingHover() {
        if (!root.pendingIntent || root.canPresentIntent(root.pendingIntent))
            return
        root.pendingIntent = null
        if (root.exchangeMounted && root._slideShortened
                && contentSlideMotion.running && !MotionTokens.reducedMotion) {
            // The queued intent that shortened this leg is gone, so nothing
            // follows it. Keeping the shortened 90ms clock would slam this
            // final menu into place while closeTimer (100ms) has not even
            // started the exit yet, turning the smooth diagonal handoff-into-
            // exit arc into a sudden snap + dead stop. Restore the remaining
            // OutCubic tail of the full `handoffDuration` from the current
            // progress (exact remaining time on OutCubic is T * cbrt(1 - s)).
            var remaining = Math.max(0, 1 - Number(root.contentSlideProgress))
            if (remaining > 0.001) {
                var fullRemaining = Math.max(1, Math.round(
                    root.handoffDuration * Math.pow(remaining, 1 / 3)))
                contentSlideMotion.stop()
                root._slideShortened = false
                root._slideShortRatio = 1
                contentSlideMotion.duration = fullRemaining
                contentSlideMotion.restart()
                root.debugLog("slide-unshortened", {
                    "slide": Math.round(Number(root.contentSlideProgress) * 1000) / 1000,
                    "duration": fullRemaining })
            }
        }
        if (!root.exchangeMounted) {
            transitionMotion.stop()
            if (root._interruptHold) {
                root._interruptHold = false
                root._openingPausedForLeave = true
                if (root.popupHovered)
                    root.resumeOpeningForHover()
            }
        }
    }

    function requestClose() {
        if (!root.open)
            return
        root.cancelPendingHover()
        if (root.retireUnrevealed())
            return
        root.retractPartialReveal()
        if (closeTimer.running)
            return
        // The close timer gives the pointer time to enter a visible popup.
        root.debugLog("closePending", { "widgetHovered": root.widgetHovered, "popupHovered": root.popupHovered })
        closeTimer.start()
    }

    function cancelClose() {
        closeTimer.stop()
    }

    // The single decision point for a leave: start the exit reveal right away
    // without waiting for an in-flight handoff, late-batch heightLag, or extra
    // dwell. `beginExit()` intentionally leaves `contentSlideMotion` and
    // `heightLagMotion` running so the arriving face finishes sliding cleanly
    // into place while the exit reveal (600ms InQuad, whose first ~120ms barely
    // moves) starts in parallel — no stalled seam in the middle, and no half-
    // second freeze before retracting.
    function tryClose() {
        if (!root.open || !BarHoverLogic.shouldClose(root.widgetHovered,
                root.popupHovered, true))
            return
        root.beginExit()
    }

    // Every path that ends this popup's life goes through here: freeze the geometry
    // glide, retract the tray's second level with it, flip `open` (the exit reveal
    // starts from that edge) and arm the cleanup for the exit's own length.
    // `contentSlideMotion` and `heightLagMotion` are deliberately NOT stopped so
    // an in-flight handoff finishes its slide cleanly as the card retracts.
    function beginExit() {
        transitionMotion.stop()
        root.transitionSerial += 1
        root.pendingIntent = null
        root._deferredRebaseSerial = -1
        // Retract any open tray submenu with the popup; otherwise it
        // stays open and greets the user stale on the next reveal.
        var tc = popupActions ? popupActions.trayMenuContent : null
        if (tc) {
            tc.closeSubmenu()
            tc.forgetCursor()
        }
        root.open = false
        root.closeRequested()
        root.armExitCleanup()
    }

    // Explicit user close with the shared exit reveal. Clears both hover
    // owners first so the close timer can actually fire for persistent
    // menus that hold widgetHovered while open.
    function requestAnimatedClose() {
        root.widgetHovered = false
        root.popupHovered = false
        root.requestClose()
    }

    // Click-driven dismiss (tray row activation, …): same cleanup the close
    // timer performs, but starting on the click frame instead of after the
    // hover grace. The exit reveal and any open tray submenu retract stay
    // visible together; intents are retained until clearIntentTimer so a
    // same-frame revive still wins over the exit.
    function dismissAnimated() {
        closeTimer.stop()
        root.beginExit()
    }

    // Retire the surface after the exit its OWN length, not the arrival's. Reads
    // the motion `onOpenChanged` has just armed (open=false runs `startReveal(0)`
    // synchronously, before this is called), so a partial leave that retracts
    // shorter also cleans up sooner.
    function armExitCleanup() {
        clearIntentTimer.interval = Math.max(MotionTokens.fast,
                Number(revealMotion.duration) || MotionTokens.fast) + 40
        clearIntentTimer.restart()
    }

    // Release the popup owner before another overlay claims the screen.
    function dismissImmediately() {
        root.debugLog("dismissed", { "open": root.open, "surfaceActive": root.surfaceActive })
        root._openingPausedForLeave = false
        root._partialRetract = false
        closeTimer.stop()
        clearIntentTimer.stop()
        revealMotion.stop()
        transitionMotion.stop()
        contentSlideMotion.stop()
        root.invalidateContentTransition()
        popup.revealProgress = 0
        root.clearHeightEndpoint()
        root.open = false
        root.widgetHovered = false
        root.popupHovered = false
        root.intent = null
        // Retained on purpose; see the guard in updateIntent. Every reader that
        // treats `currentIntent` as "nothing shown" also requires `open` or
        // `surfaceActive` (retireUnrevealed returns early when closed,
        // retractPartialReveal and remeasureAndRebase only run during an open,
        // isExiting needs surfaceActive), and the input region is null whenever
        // surfaceActive is false, so a retained intent while closed is unobservable.
        root.pendingIntent = null
        root._transitionOutgoingIntent = null
        root._reviving = false
        root.transitionSerial += 1
        root.transitionProgress = 1
        root.surfaceActive = false
    }

    color: "transparent"
    exclusionMode: ExclusionMode.Ignore
    // Keep the layer-shell surface fixed at screen size; only the inner
    // clipped content animates so per-frame resizes never cross a protocol
    // commit boundary.
    implicitWidth: root.surfaceSized
        ? Math.max(1, root.regionRect.width) : (screen ? screen.width : root.screenWidth)
    implicitHeight: root.surfaceSized
        ? Math.max(1, root.regionRect.y + root.regionRect.height)
        : (screen ? screen.height : root.screenHeight)
    // Keep the host full-screen; the inner popup owns its absolute bar-adjacent
    // placement so an upward popup can occupy the space above a bottom bar.
    // "fullscreen" (default): a full-screen transparent surface with a small
    // input mask, which is the configuration that has been failing. "sized":
    // the surface itself is only as large as the popup, so the whole surface is
    // the input region and no mask is involved at all — the way an ordinary menu
    // window is built. A client cannot order two surfaces within one layer, and
    // this is the last structural difference from a normal menu that has not
    // been tested.
    readonly property bool surfaceSized: Services.SettingsService.popupSurfaceMode === "sized"
    anchors {
        top: true
        bottom: !root.surfaceSized
        left: true
        right: !root.surfaceSized
    }
    margins {
        top: 0
        bottom: 0
        left: root.surfaceSized ? Math.max(0, root.regionRect.x) : 0
        right: 0
    }
    // No input when closed; the window otherwise masks only the popup.
    // Keep the visual/input region alive for the exit reveal after open flips
    // false; clearing it at close start cuts the second layer off immediately.
    // The region follows the union of the displayed container and its committed
    // target: driven by the animated width alone it lagged the summon, leaving
    // the second level painted outside it. The union also keeps the region wide
    // until a retract glide has actually finished.
    //
    // Note: do NOT offer a "whole surface" mask as a diagnostic. The close rule
    // needs the *widget* hover, and a full-screen mask keeps the popup above the
    // bar permanently, so widgetHovered can never return and every popup dies
    // immediately — the mode breaks the shell rather than isolating the mask.
    mask: Region {
        item: !root.surfaceActive ? null
            : (root.surfaceSized ? popupFullRegion : popupInputRegion)
    }
    // Do not keep a full-screen transparent surface above the settings window
    // when no bar popup is open or completing its reveal.
    visible: root.surfaceActive

    // In "sized" mode the window is exactly the popup, so the whole surface is
    // the input region and no sub-rect mask is needed. This item exists only to
    // give the mask a source in that mode; it paints nothing. It is a child of
    // the root, not of popupViewport, because the viewport is deliberately
    // larger than the window and offset from it.
    Item {
        id: popupFullRegion
        objectName: "popupFullRegion"
        anchors.fill: parent
    }

    // Close after MotionTokens.fast if both hover owners are gone.
    Timer {
        id: closeTimer
        interval: MotionTokens.fast
        onTriggered: {
            if (!BarHoverLogic.shouldClose(root.widgetHovered, root.popupHovered, true))
                return
            // "No owner holds hover" is not the same as "the pointer left".
            // Measured on the desktop: crossing the primary's right edge into
            // the submenu column produced a leave at 1366.9,113.5 — inside the
            // committed input region, with the pointer demonstrably still over
            // the popup. Closing on that is what made the first expand dead:
            // no highlight, no click, popup gone. So a leave whose last known
            // position is still inside the region is treated as the pointer
            // being handed off, and re-arms the close instead of closing.
            // Bounded, so a genuinely departed pointer still closes promptly.
            if (root._departureInsideRegion && root._regionLeaveBudget > 0) {
                root._regionLeaveBudget -= 1
                root.debugLog("closeDeferred", {
                    "departure": String(root._lastDeparture),
                    "budget": root._regionLeaveBudget,
                })
                closeTimer.restart()
                return
            }
            root.debugLog("closed", { "revealProgress": Number(popup.revealProgress) })
            root.tryClose()
        }
    }

    // Slide the stacked layers together; geometry is the only reveal channel.
    NumberAnimation {
        id: revealMotion
        target: popup
        property: "revealProgress"
        // The settled default; `startReveal` always assigns the real recipe
        // before restarting, so this is only what a reveal looks like if that
        // ever stops happening.
        duration: MotionTokens.reducedMotion ? MotionTokens.fast : MotionTokens.settingsSlide
        onFinished: {
            if (root._partialRetract)
                root._partialRetract = false
            // Pick up any geometry deferred mid-slide so the final size
            // settles with one gentle motion after the reveal, not a bounce.
            // Flush a deferred post-exchange rebase first so B measures with
            // settled slots instead of reveal-held heights.
            if (root.open && root._interruptFraming && root.contentSlideProgress >= 1) {
                root.settleContentSlide()
                return
            }
            if (popup.revealProgress > 0.99 && root.open) {
                if (root._deferredRebaseSerial >= 0) {
                    var serial = root._deferredRebaseSerial
                    root._deferredRebaseSerial = -1
                    root.remeasureAndRebase(serial)
                } else {
                    root.retargetGeometry(root.currentIntent)
                }
            }
        }
    }

    // Single shared progress clock for replacement glides. Displayed geometry
    // is a pure function of transitionProgress (see onTransitionProgressChanged);
    // position and size use MotionTokens.medium + Easing.OutQuint, content stays
    // fully opaque, exchange fires at exchangeThreshold.
    NumberAnimation {
        id: transitionMotion
        target: root
        property: "transitionProgress"
        from: 0
        to: 1
        // Assigned by startGlide() (medium) and by an interrupted
        // replacement's pre-commit hold (fast). A settled replacement runs no
        // clock at all - it is committed one event-loop turn later (see
        // scheduleExchangeCommit).
        duration: root.glideDuration
        easing.type: Easing.OutQuint
    }

    onTransitionProgressChanged: root.handleTransitionProgress()

    // Dedicated content slide clock: slow enough to read as a deliberate
    // stagger after the shell glide; reduced motion settles instantly.
    NumberAnimation {
        id: contentSlideMotion
        target: root
        property: "contentSlideProgress"
        // No fixed `from`: the slide always starts at the value the property
        // already holds (0 at a commit, mid-flight when a newer intent
        // retargets the exchange), so accelerating it continues the visible
        // frame instead of snapping the seam back to the old panel's edge.
        to: 1
        duration: root.handoffDuration
        // The shortened tail starts at the current OutCubic velocity.
        easing.type: root._slideShortened ? Easing.BezierSpline : Easing.OutCubic
        easing.bezierCurve: root._slideShortCurve
        onFinished: root.settleContentSlide()
    }

    // The exchange's own render pass, on the exchange's own clock.
    onContentSlideProgressChanged: root.applyExchangeProgress()

    // Resume visible height motion from the frame held at batch arrival.
    //
    // This is the ONLY size channel that is not already the handoff's own clock
    // (`exchangeWindowHeight` and the frame width both read `contentSlideProgress`
    // directly: audited per frame, `displayWidth/Height` equal
    // `from + (to - from) * contentSlideProgress` to the pixel, with
    // `exchangeProgress === contentSlideProgress`). A tray row batch that lands
    // mid-slide moves the MEASURED endpoint, and the residual is eased here - so
    // it used to resolve on `medium` + InOutQuad, i.e. a second, slower rhythm for
    // the height alone: the rows arrived on the slide's curve while the frame's
    // height trailed them by up to 160ms.
    //
    // It now runs the same token and the same curve as the slide, so the height
    // cannot be on a different rhythm from the content it frames.
    NumberAnimation {
        id: heightLagMotion
        target: root
        property: "_heightLag"
        to: 0
        duration: MotionTokens.reducedMotion ? 0 : root.handoffDuration
        easing.type: Easing.OutCubic
    }

    // Clear the intent only after the exit reveal has finished so the
    // fading layers remain intact during the staggered fade.
    //
    // The interval is ARMED per exit (see armExitCleanup) instead of being a fixed
    // `popup.revealDuration + 40`: that constant is the arrival's 600ms, while the
    // retract now runs `page`. A fixed longer wait would keep this full-screen
    // layer-shell surface mapped - and its input region carved out of the desktop -
    // for a third of a second after the last pixel was painted.
    Timer {
        id: clearIntentTimer
        interval: popup.revealDuration + 40
        onTriggered: {
            if (!root.open) {
                root.invalidateContentTransition()
                root.intent = null
                // Retained on purpose; see the guard in updateIntent. Every reader that
        // treats `currentIntent` as "nothing shown" also requires `open` or
        // `surfaceActive` (retireUnrevealed returns early when closed,
        // retractPartialReveal and remeasureAndRebase only run during an open,
        // isExiting needs surfaceActive), and the input region is null whenever
        // surfaceActive is false, so a retained intent while closed is unobservable.
                root.surfaceActive = false
                root.clearHeightEndpoint()
            }
        }
    }

    // Let current-intent bindings settle before starting the reveal. Without
    // this one event-loop turn, the first frame can use the menu's fallback
    // height and reveal only part of the measured content.
    // For tray menus the DBus fetch is async; hold the reveal briefly so
    // the first frame already contains rows and the content layer does not
    // pop in mid-slide.
    Timer {
        id: revealStartTimer
        interval: 16
        repeat: false
        property int trayAttempts: 0
        property int trayStableTicks: 0
        property int trayLastCount: -1
        property real trayLastHeight: -1
        function resetTrayWait() {
            trayAttempts = 0
            trayStableTicks = 0
            trayLastCount = -1
            trayLastHeight = -1
        }
        onTriggered: {
            // An interrupted exchange already owns the frame: the reveal is held
            // at the fraction the pointer was looking at and the slide places it
            // from there. Two lines below this timer assigns the frame and the
            // travel distance outright, which is the snap this capture exists to
            // prevent.
            if (root._interruptHold)
                return
            if (root.open && root.surfaceActive) {
                // The tray's readiness wait can outlive its trigger hover.
                if (!root.popupPainted && !root.canPresentIntent(root.currentIntent)) {
                    root.retireUnrevealed()
                    return
                }
                // The tray body only exists once an intent has armed the loader,
                // and this timer can also fire on the very tick that armed it.
                var trayContent = root.popupActions ? root.popupActions.trayMenuContent : null
                var isTray = root.currentIntent && root.currentIntent.actionKind === "tray" && trayContent
                if (isTray) {
                    // Long DBus menus (clash-verge/fcitx) arrive in batches:
                    // liveCount climbs 0→N→M while delegates measure. Starting
                    // at the first batch makes later batches jump mid-slide,
                    // so wait until count AND column height are stable.
                    var loading = trayContent.menuLoading || trayContent.resolvedMenuHandle == null
                    var count = Number(trayContent.liveCount)
                    var colH = Math.round(Number(trayContent.rawColumnHeight))
                    if (!loading && count > 0 && count === trayLastCount && colH === Math.round(trayLastHeight)) {
                        trayStableTicks++
                    } else {
                        trayStableTicks = 0
                        trayLastCount = (!loading && count > 0) ? count : trayLastCount
                        trayLastHeight = (!loading && count > 0) ? colH : trayLastHeight
                        // Fresh handle/count resets the baseline without counting
                        // this tick as stable.
                        if (loading || count <= 0) {
                            trayLastCount = -1
                            trayLastHeight = -1
                        }
                    }
                    var settled = !loading && count > 0 && trayStableTicks >= 4
                    if (!settled && trayAttempts < 60) {
                        trayAttempts++
                        restart()
                        return
                    }
                }
                // An exchange owns the frame right now (a replacement landed
                // while this reveal was still waiting for its content). The two
                // lines below assign the frame and the travel distance outright,
                // which mid-slide is a snap: wait for the slide, then reveal from
                // the endpoint it lands on. The slide is bounded by its own token,
                // so this defers rather than stalls.
                if (root.exchangeSlideOwnsGeometry) {
                    restart()
                    return
                }
                var coldWaitedMs = revealStartTimer.trayAttempts * 16
                revealStartTimer.resetTrayWait()
                root.updateTargetGeometry(root.currentIntent, true)
                root.revealDistance = Math.max(root.targetHeight, root.displayHeight, 1)
                // TEMP-PROBE [DEBUG-cold1]: coldWaitedMs added to the log.
                root.debugLog("reveal-start", { "h": Math.round(root.targetHeight),
                    "progress": Number(popup.revealProgress),
                    "kind": root.currentIntent ? String(root.currentIntent.actionKind || "") : "",
                    "coldWaitedMs": coldWaitedMs })
                root.startReveal(1)
            }
        }
    }

    // Keep popupHovered in sync via non-blocking observation; widgetHovered
    // is driven by the external owner (BarContent/widget HoverHandler).
    onOpenChanged: {
        // Reveal is re-driven by the open state; visibility itself stays on
        // the surfaceActive binding so parents and children never read each
        // other's effective visibility (which deadlocks at false).
        if (open) {
            // A revive interrupts the exit reveal: keep the current reveal
            // position and slide it back open so geometry, height and content
            // keep their continuous transition instead of snapping.
            var revived = root._reviving
            root._reviving = false
            if (revived) {
                revealStartTimer.stop()
                // An interrupted exchange owns the reveal: it was frozen on the
                // frame the pointer left, and reversing it here is what made a
                // closing tray menu expose more of itself after the pointer had
                // already moved to the next widget.
                if (root._interruptFraming)
                    root.startReveal(root._interruptReveal)
                else if (!root._interruptHold)
                    root.startReveal(1)
                return
            }
            // Fresh opens always slide from the start. Without this snap a
            // reopen after cleanup resumes mid-travel and the content appears
            // instantly at partial height.
            root.debugLog("reveal-snap", { "progressBefore": Number(popup.revealProgress) })
            revealMotion.stop()
            popup.revealProgress = 0
            revealStartTimer.resetTrayWait()
            if (MotionTokens.reducedMotion) {
                revealStartTimer.stop()
                root.updateTargetGeometry(root.currentIntent, true)
                root.revealDistance = Math.max(root.targetHeight, root.displayHeight, 1)
                root.startReveal(1)
            } else {
                revealStartTimer.restart()
            }
        } else {
            revealStartTimer.stop()
            // Retract an interrupted frame as a unit. Dropping its placement
            // here would jump back to the old reveal transform on the first tick.
            if (root._interruptFraming) {
                root._interruptExitDistance = Math.max(root.revealDistance, root.targetHeight,
                        root._interruptBodyHeight + root._interruptBandHeight)
            } else {
                root._interruptHold = false
            }
            root.debugLog("reveal-exit-start", { "progress": Number(popup.revealProgress) })
            // Expand the exit travel only when the popup is fully revealed
            // (progress ~1) so the offset change is invisible (Y=0 at 1).
            // Mid-reveal closes keep the current distance to avoid a backward jump.
            if (popup.revealProgress > 0.99) {
                root.revealDistance = Math.max(root.targetHeight, root.displayHeight, root.revealDistance, 1)
            }
            root.startReveal(0)
        }
        if (!open)
            root._hasRevealed = false
        else
            root._hasRevealed = true
    }

    // Release the flip once the container glides home after the submenu
    // closes; the shift binding keeps the primary static until then.
    onDisplayXChanged: {
        if (root.submenuFlipped && Math.abs(root.displayX - root.flipBaseX) < 1) {
            var tc = popupActions ? popupActions.trayMenuContent : null
            if (tc && Number(tc.extraWidth) > 0)
                return
            root.submenuFlipped = false
            if (tc) tc.submenuFlipped = false
        }
    }

    // Public geometry owner keeps screen-relative coordinates stable for
    // diagnostics and callers; the visual owner below is clipped separately.
    Item {
        id: popupGeometry
        objectName: "popupGeometry"
        x: root.displayX
        y: root.displayY
        width: root.displayWidth
        height: root.displayHeight
    }

    // Fixed outer host; the viewport ends at the bar edge so the translucent
    // bar surface cannot reveal the popup while it retracts underneath it.
    Item {
        id: popupViewport
        objectName: "popupViewport"
        // In "sized" mode the window's left edge sits at the region's x, so the
        // viewport shifts back to keep every child expressed in screen
        // coordinates. Nothing inside the viewport needs to know which mode is
        // active — the container math is unchanged.
        x: root.surfaceSized ? -Math.max(0, root.regionRect.x) : 0
        y: root.direction === "down"
                ? root.activeBarHeight + root.activeFloatingMargin : 0
        width: root.activeScreenWidth
        height: root.direction === "down"
                ? root.activeScreenHeight - root.activeBarHeight - root.activeFloatingMargin
                : root.activeScreenHeight - root.activeBarHeight - root.activeFloatingMargin
        clip: true

        // Input-region owner for the layer-shell mask.
        //
        // Driven by the COMMITTED target geometry only, never by the animating
        // container. That distinction is the whole point: every geometry change
        // of a Region's item re-commits wl_surface.set_input_region, and the
        // compositor re-evaluates pointer focus on each one. The container
        // width glides 260→512 across the submenu flight, so an
        // animation-following mask re-committed the region ~30 times per open,
        // and each commit could hand the pointer away mid-flight. A leave is
        // not self-healing: the pointer only comes back on physical motion, so
        // a user who parks the cursor on the arriving panel sees no highlight
        // and no click until they wiggle the mouse.
        //
        // target* is committed synchronously when the submenu is summoned
        // (computeAndCommitTargets reacts to extraWidth), so the region already
        // covers the second level on the first frame of the summon and then
        // holds still for the whole 500ms flight.
        Item {
            id: popupInputRegion
            objectName: "popupInputRegion"
            // Bound to a latched rect, not to the four target properties
            // directly. Four independent bindings meant four separate geometry
            // changes per commit, and every one of those silently re-commits
            // wl_surface.set_input_region and makes the compositor re-evaluate
            // pointer focus. Measured on the first open of a session: six region
            // commits while the surface was still settling, then one more when
            // the submenu was summoned. The target geometry converges over
            // several property updates, so the region swept with it.
            x: root.regionRect.x
            y: root.regionRect.y
            width: root.regionRect.width
            height: root.regionRect.height
        }

        // Position the rendered popup inside the bar-edge clipping viewport.
        Item {
            id: popupContainer
            objectName: "popupContainer"
            // The box the pointer and the geometry live in - NOT a clip owner.
            // The clip that cuts a leaving face is the exchange window inside
            // the content slot, which travels on the slide's own clock; this
            // rect stays on the geometry glide so the surface's hover area is
            // never narrower than the committed panel (a container that shrank
            // with the frame would drop `popupHovered` on a tray whose submenu
            // is still standing beside it, and the close timer would run off
            // that).
            width: root.displayWidth
            height: root.revealViewportHeight
            x: root.displayX
            // Bottom-bar popups keep the painted stack against the bar as it resizes.
            y: root.direction === "up"
                ? Math.max(0, popupViewport.height - popup.sidebarLayer.height
                    - popup.contentLayer.height - 1)
                : root.displayY - popupViewport.y

            // Non-blocking hover bridge on the popup surface.
            HoverHandler {
                id: popupHoverHandler
                blocking: false
                onHoveredChanged: {
                    root._pointerInPopup = hovered
                    root._syncPopupHovered()
                    // The compositor's own view of the pointer, before any
                    // MouseArea filtering. When the panel is visibly under the
                    // cursor but nothing on it reacts, this is the only source
                    // that says whether the pointer is still ours at all — and
                    // its last known position on the way out is where delivery
                    // actually stopped.
                    if (!hovered && root.debugEnabled)
                        root.debugLog("popupPointerGone", {
                            "lastRaw": root._lastRawPoint,
                            "region": root._debugRect(popupInputRegion),
                        })
                }
                // Read the `point` PROPERTY. pointChanged() takes no parameter
                // in C++ (`void pointChanged();` on QQuickSinglePointHandler),
                // so a `function(point)` handler receives undefined and
                // `point.position` throws on every event — which silently left
                // _lastRawPoint null forever and made a healthy surface look
                // like one that had never seen the pointer. 519 of those
                // TypeErrors were sitting in the log the whole time.
                onPointChanged: {
                    var p = point
                    root._lastRawPoint = p ? {
                        "x": Math.round(p.position.x * 10) / 10,
                        "y": Math.round(p.position.y * 10) / 10,
                        "sx": Math.round(p.scenePosition.x * 10) / 10,
                        "sy": Math.round(p.scenePosition.y * 10) / 10,
                    } : null
                }
            }

            // Flip compensation: both layers glide right by the container's
            // leftward expansion delta, so the primary column is pixel-static
            // on screen for the whole flip engage/settle cycle.
            Binding { target: popup.sidebarLayer; property: "x"; value: root.contentShiftX }
            Binding { target: popup.contentLayer; property: "x"; value: root.contentShiftX }
            // Keep a bottom rail attached to the live clip during a handoff.
            Binding {
                target: popup.sidebarLayer
                property: "y"
                when: root.direction === "up"
                value: Math.max(0, popup.contentLayer.height - 1)
            }
            // An interrupted exchange resizes the rail band to reveal it from the
            // bar edge, and BOTH slots derive their layout from that band:
            // `contentSlot.y` (down) is `sidebarSlot.height - 1`, and the container
            // of a bottom bar re-anchors on `sidebarSlot.height + contentSlot.height`.
            // Letting the band's reveal drive those moved the layer origin mid-
            // exchange - measured on the bottom run: the content layer rose 25.4px
            // and the slot's own clip then cut the relocated frame's top. Hold the
            // slot's LAYOUT height at the rail's for the duration instead.
            Binding {
                target: popup.sidebarLayer
                property: "height"
                when: root._interruptFraming
                value: root.exchangeRailHeight
            }

            // Two-layer surface; vertical orientation with direction driven by
            // the bar position (top -> Down, bottom -> Up).
            TwoLayerPopup {
                id: popup
                orientation: TwoLayerPopup.Orientation.Vertical
                clipVertical: false
                direction: root.direction === "up" ? TwoLayerPopup.Direction.Up : TwoLayerPopup.Direction.Down
                opening: root.open
                width: popupContainer.width
                height: popupContainer.height
                revealProgress: 0
                // Content and identity slide together from frame one, which is
                // also `TwoLayerPopup`'s own default now. The old 200ms
                // contentDelay held the content layer behind the bar for the
                // first ~1/3 of travel, so it popped in around 3/4 - and these
                // two layers are stacked, not side by side, so the delay could
                // only ever show as a gap under the header.
                contentDelay: 0
                // Lets the layer know the rail is optional, so it reads the
                // rail's live height instead of latching the previous one.
                railCollapsible: root.identityHidden
                animateLayerOpacity: false
                // A readiness wait can remeasure the stack while fully hidden.
                opacity: revealProgress > 0 ? 1 : 0
                transform: Translate { y: root._interruptExitShift }
                sidebarOffset: root.identityOffset
                contentOffset: root.slideOffset
                // Single source of truth: the reveal lives while the surface is
                // active, covering both the open state and the exit slide window.
                visible: root.surfaceActive

                // Identity layer bound to the current intent; updates in place when
                // the hovered tray delegate changes so no overlapping windows appear.
                // Persistent context menus expose the header close affordance.
                //
                // Loaded on the first intent instead of built at startup: the two
                // identities below measure 100ms cold between them, per screen,
                // per shell start, for a popup nobody had opened yet (the
                // measurement behind _popupBodiesArmed). Synchronous on purpose:
                // the first reveal measures this rail in the same call that arms
                // it, and a deferred load would size the surface against an empty
                // rail.
                sidebarData: Loader {
                    id: identityLoader
                    active: root._popupBodiesArmed
                    asynchronous: false
                    // Left unsized on purpose: a sized Loader copies its own size
                    // onto the loaded item, which would replace the slot's own
                    // width/height bindings with a duplicate of them.
                    sourceComponent: Component {
                        // A body-only intent (the mod-key window hint) collapses
                        // this to zero. Hidden, not merely short: `TwoLayerPopup`
                        // derives its slot size from `childrenRect`, which ignores
                        // invisible children - a zero-height wrapper with a 48px
                        // identity still inside would keep the slot 48 tall and
                        // leave the body offset by a band nothing paints.
                        Item {
                            objectName: "popupIdentityTransition"
                            // The exchange FRAME, exactly like the body window:
                            // the band that is cut by a moving edge. Interpolating
                            // rather than taking the incoming face alone is what
                            // keeps a wider outgoing rail intact on the first
                            // frame of a media -> tray hop, and what lets a
                            // leaving rail be clipped by the same edge the rows
                            // beside it are clipped by.
                            width: root.exchangeFaceWidth
                            implicitWidth: root.exchangeFaceWidth
                            // Per-face rail presence, interpolated: a body-only
                            // incoming does not erase the outgoing rail, and the
                            // band collapsing to 0 is what carries the incoming
                            // body up to its resting offset through
                            // TwoLayerPopup's own contentSlot.y.
                            height: root._interruptFraming
                                    ? root._interruptBandFrameHeight : root.exchangeRailHeight
                            implicitHeight: root.exchangeRailHeight
                            visible: root._interruptFraming
                                    ? root._interruptBandFrameHeight > 0.5
                                    : root.exchangeRailHeight > 0.5
                            clip: true
                            // The band is placed, not resized, when an exchange
                            // was interrupted: a transform cannot re-enter
                            // `sidebarSlot.height` (`childrenRect`), which is what
                            // the body slot's own y is derived from - writing the
                            // offset into `y` moved the rows with it.
                            transform: Translate {
                                y: root._interruptFraming
                                        ? root._interruptBandFrameTop - root._bandLayerOriginY : 0
                            }

                            // Incoming identity enters from the right and settles in
                            // the same slot as the outgoing header.
                            BarPopupIdentity {
                                objectName: "popupIdentity"
                                z: 1
                                // The rail's light lands on the layer above the band's
                                // clip, because a halo is painted outside its host and
                                // the band is exactly as tall as the rail.
                                haloHost: identityHaloLayer
                                // Paint comes from the shared descriptor, not from a
                                // local ternary: every layer of an exchange reads its
                                // opacity and offset off the same pure function.
                                readonly property var paint: root.incomingPaint
                                // The rail is an opaque rectangle: fading only its
                                // two text layers left the BAND itself at full
                                // opacity for the whole crossfade - the snapshot
                                // caught the outgoing rail at 1.0 while the
                                // incoming body was at 0.13, which is the wide
                                // title strip hanging over the narrow rows. Both
                                // rails now translate at full opacity, against the
                                // one seam both bodies use.
                                opacity: paint.opacity
                                foregroundOpacity: 1
                                // Its OWN face width, off the shared seam.
                                width: paint.width
                                x: paint.x
                                // A body-only face has no rail to show; it is not
                                // painted at a stale x instead.
                                visible: !root.identityHidden
                                // Down: the band's top edge is shared. Up: the bar
                                // side is the shared edge, so the rail sits on the
                                // band's bottom (the frame clips the overshoot as
                                // the band collapses). An interrupted exchange
                                // pins the arriving rail to its own resting spot in
                                // the band, so the band reveals it instead of a
                                // frozen fraction carrying it up.
                                y: root._interruptFraming
                                        ? root._interruptRestBandTop - root._interruptBandFrameTop
                                        : (root.direction === "up" ? root.exchangeRailHeight - height : 0)
                                title: root.currentIntent ? (root.currentIntent.title || "") : ""
                                iconSource: root.currentIntent ? (root.currentIntent.iconSource || "") : ""
                                tintIcon: root.currentIntent ? root.currentIntent.tintIcon === true : false
                                summary: root.currentIntent ? (root.currentIntent.summary || "") : ""
                                // Opt-in, and only the mod-key hint opts in: its two
                                // lines are rewritten while the panel sits still, so a
                                // cut reads as a glitch. Every other rail is set once
                                // per open and keeps the plain swap.
                                animatedText: root.currentIntent ? root.currentIntent.animatedText === true : false
                                changeFlash: root.currentIntent ? root.currentIntent.changeFlash === true : false
                                announceToken: root.currentIntent ? Number(root.currentIntent.announceToken || 0) : 0
                                hostWidth: root.incomingFaceWidth
                                showClose: root.currentIntent ? String(root.currentIntent.kind || "") === "context" : false
                                onCloseRequested: root.requestAnimatedClose()
                            }

                            // Outgoing identity leaves to the left during replacement.
                            BarPopupIdentity {
                                objectName: "popupIdentityOutgoing"
                                z: 0
                                readonly property var paint: root.outgoingPaint
                                // Same translation contract as the incoming rail:
                                // full opacity, its own face width, the shared
                                // seam.
                                opacity: paint.opacity
                                foregroundOpacity: 1
                                width: paint.width
                                // Mounted AND railed: the two facts are separate,
                                // and the rail only exists for a face that has one.
                                visible: root.exchangeMounted && !root.outgoingIdentityHidden
                                x: paint.x
                                // The leaving rail keeps the pixels it had already
                                // revealed: it is pinned to the band position it
                                // was captured at and only travels horizontally.
                                y: root._interruptFraming
                                        ? root._interruptBandTop - root._interruptBandFrameTop
                                        : (root.direction === "up" ? root.exchangeRailHeight - height : 0)
                                title: root._transitionOutgoingIntent ? (root._transitionOutgoingIntent.title || "") : ""
                                iconSource: root._transitionOutgoingIntent ? (root._transitionOutgoingIntent.iconSource || "") : ""
                                tintIcon: root._transitionOutgoingIntent ? root._transitionOutgoingIntent.tintIcon === true : false
                                summary: root._transitionOutgoingIntent ? (root._transitionOutgoingIntent.summary || "") : ""
                                hostWidth: root.outgoingFaceWidth
                                showClose: false
                                // Where the light lands is a property of the rail, not
                                // of which face it is, so the leaving rail names the
                                // same layer. It announces nothing today (its intent is
                                // not wired to a flash), and this keeps that from being
                                // the reason a future one would have nowhere to glow.
                                haloHost: identityHaloLayer
                            }
                        }
                    }
                }

                // Keep both menu bodies in one content host so only the active
                // intent contributes to the popup height and visible surface.
                //
                // Loaded on the first intent instead of built at startup: the
                // bodies below measure 238ms cold, per screen, per shell start,
                // for a popup nobody had opened yet (the measurement behind
                // _popupBodiesArmed). Synchronous on purpose: the same call that
                // arms the loader measures these bodies to size the surface.
                contentData: Loader {
                    id: bodyLoader
                    active: root._popupBodiesArmed
                    asynchronous: false
                    // Left unsized on purpose, see identityLoader above.
                    sourceComponent: Component {
                        Item {
                            objectName: "popupContentSlot"
                            // THE INPUT CANVAS, and it stays one for the whole life
                            // of the popup: the tray's second-level band, its flipped
                            // variant and the mask's allowance are all measured from
                            // this rect, so it may not narrow for a slide. The
                            // surface that cuts a moving face is the exchange window
                            // inside it.
                            width: root.popupContentWidth
                            implicitWidth: root.popupContentWidth
                            implicitHeight: root.popupHeightForIntent(root.currentIntent)
                            // THE VISIBLE FRAME HEIGHT, on the exchange's own clock:
                            // from the height latched at commit to the incoming
                            // content's measured height. Not a second clock - at
                            // progress 1 this is exactly `popupHeightForIntent()`,
                            // the resting slot height, so the terminal frame cannot
                            // differ from the rest. The Behaviour this replaces WAS
                            // that second clock: it re-eased from the live value on
                            // every frame while the content was still measuring, then
                            // ran its own 240ms after the slide it was meant to
                            // accompany.
                            height: root.exchangeWindowHeight
                            // Resting contract: clip at the canvas, since an open tray
                            // submenu is the only intentional overflow. During an
                            // exchange the window below clips at the moving frame.
                            clip: root._interruptFraming ? false
                                    : (root.contentBodiesDisplaced
                                        || !root.traySubmenuPanelAttached)
                            enabled: root.contentInteractive
                            onImplicitHeightChanged: {
                                // Record first: this handler is outside the implicitHeight
                                // binding, so it is the safe place to latch the value the
                                // binding will fall back on while rows are still missing.
                                root.noteMeasuredHeight()
                                root.updateTargetGeometry(root.currentIntent)
                            }
                            onImplicitWidthChanged: root.scheduleWidthRetarget()

                            // Retarget the layer-shell mask when a tray submenu grows or retracts.
                            // extraWidth is the only channel needed: it flips 0<->panelWidth once
                            // per open, which is exactly when the mask must widen. Retargeting on
                            // submenuProgress instead restarted the geometry glide on every frame of
                            // the slide, pinning displayWidth at its old value until the animation
                            // ended: the panel was painted outside the input region the whole time,
                            // so hover and taps stayed dead until the mask caught up afterwards.
                            Connections {
                                target: popupActions.trayMenuContent
                                function onExtraWidthChanged() {
                                    root.updateTargetGeometry(root.currentIntent)
                                }
                            }

                            // The bodies themselves are ids of THIS scope, which the
                            // enclosing file cannot see, so they are republished for
                            // the host to measure and read the tray menu from.
                            readonly property var actionsBody: popupActions
                            readonly property var outgoingActionsBody: popupActionsOutgoing
                            readonly property var contextBody: contextPopupActions

                            // THE EXCHANGE WINDOW. The one item that owns the
                            // moving clip, and the reason the two faces read as one
                            // panel: its width is the exchange frame (the union of
                            // the two faces' intervals, interpolated on the slide
                            // clock) while an exchange is mounted, and the resting
                            // canvas otherwise. Both faces are children of it, so
                            // neither can paint outside the frame and neither can be
                            // clipped at a stale width.
                            Item {
                                objectName: "popupExchangeWindow"
                                width: root.contentBodiesDisplaced
                                        ? root.exchangeFaceWidth : root.popupContentWidth
                                // THE FRAME. Normally the slot's own height, which
                                // the exchange morphs on the slide clock. An
                                // interrupted exchange instead renders the VISIBLE
                                // intersection: it converges from the contour the
                                // pointer was looking at to the arriving face's own
                                // resting rect, so the leaving panel is cut at the
                                // edge that is actually moving and the arriving one
                                // is revealed by it rather than by a reveal fraction
                                // and a travel distance it inherited.
                                height: root._interruptFraming
                                        ? root._interruptFrameHeight : parent.height
                                y: root._interruptFraming
                                        ? root._interruptFrameTop - root._bodyLayerOriginY : 0
                                clip: root.contentBodiesDisplaced
                                        || !root.traySubmenuPanelAttached

                                // Settings section-block surfaces under the rows: one
                                // per face, each travelling with its own face. A
                                // single backdrop at x 0 stayed behind while the
                                // rows slid off it, so the band showed through under
                                // the arriving panel - a section colour with no rows
                                // on it.
                                Rectangle {
                                    objectName: "popupContentSurface"
                                    // The face, not the slot it sits in: the slot is
                                    // the input canvas and is wider than the panel.
                                    x: Number(root.exchangeGeometry.incomingX)
                                    // Its own rail edge, not the arriving body's
                                    // resting top: during an interrupted exchange
                                    // the band is still being revealed while the
                                    // rows are already pinned at rest, and the strip
                                    // between the two used to be painted by nobody.
                                    // See _interruptSectionRect.
                                    y: root._interruptFraming
                                            ? root._interruptIncomingSection.y
                                            : (root.direction === "down" ? -1 : 0)
                                    width: root.incomingFaceWidth
                                    height: root._interruptFraming
                                            ? root._interruptIncomingSection.height
                                            : parent.height + 1
                                    color: LazerTheme.settingsSection
                                    clip: true

                                    // Architectural footer echo: subtle double-stepped 14-deg
                                    // corner wedge + 2px accent baseline on the free outer edge.
                                    Rectangle {
                                        id: incomingFooterWedgeOuter
                                        y: root.direction === "down" ? parent.height - height : 0
                                        width: 58
                                        height: 10
                                        x: parent.width - width + 6
                                        radius: 0
                                        antialiasing: true
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.08 : 0.10)
                                        transform: Matrix4x4 {
                                            matrix: Qt.matrix4x4(
                                                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * incomingFooterWedgeOuter.height / 2,
                                                0, 1, 0, 0,
                                                0, 0, 1, 0,
                                                0, 0, 0, 1)
                                        }
                                    }

                                    Rectangle {
                                        id: incomingFooterWedgeInner
                                        y: root.direction === "down" ? parent.height - height : 0
                                        width: 30
                                        height: 10
                                        x: parent.width - width + 6
                                        radius: 0
                                        antialiasing: true
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.15 : 0.17)
                                        transform: Matrix4x4 {
                                            matrix: Qt.matrix4x4(
                                                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * incomingFooterWedgeInner.height / 2,
                                                0, 1, 0, 0,
                                                0, 0, 1, 0,
                                                0, 0, 0, 1)
                                        }
                                    }

                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        y: root.direction === "down" ? parent.height - height : 0
                                        height: 2
                                        radius: 0
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.38 : 0.46)
                                    }
                                }

                                // The leaving face carries its own band out with it,
                                // ending at the rail edge it still paints: its rows
                                // are cut by the frame, so a section that stopped at
                                // the frame instead would leave the gap between the
                                // two visible.
                                Rectangle {
                                    objectName: "popupContentSurfaceOutgoing"
                                    x: Number(root.exchangeGeometry.outgoingX)
                                    y: root._interruptFraming
                                            ? root._interruptOutgoingSection.y
                                            : (root.direction === "down" ? -1 : 0)
                                    width: root.outgoingFaceWidth
                                    height: root._interruptFraming
                                            ? root._interruptOutgoingSection.height
                                            : parent.height + 1
                                    color: LazerTheme.settingsSection
                                    clip: true
                                    visible: root.exchangeGeometry.committed

                                    Rectangle {
                                        id: outgoingFooterWedgeOuter
                                        y: root.direction === "down" ? parent.height - height : 0
                                        width: 58
                                        height: 10
                                        x: parent.width - width + 6
                                        radius: 0
                                        antialiasing: true
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.08 : 0.10)
                                        transform: Matrix4x4 {
                                            matrix: Qt.matrix4x4(
                                                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * outgoingFooterWedgeOuter.height / 2,
                                                0, 1, 0, 0,
                                                0, 0, 1, 0,
                                                0, 0, 0, 1)
                                        }
                                    }

                                    Rectangle {
                                        id: outgoingFooterWedgeInner
                                        y: root.direction === "down" ? parent.height - height : 0
                                        width: 30
                                        height: 10
                                        x: parent.width - width + 6
                                        radius: 0
                                        antialiasing: true
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.15 : 0.17)
                                        transform: Matrix4x4 {
                                            matrix: Qt.matrix4x4(
                                                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * outgoingFooterWedgeInner.height / 2,
                                                0, 1, 0, 0,
                                                0, 0, 1, 0,
                                                0, 0, 0, 1)
                                        }
                                    }

                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        y: root.direction === "down" ? parent.height - height : 0
                                        height: 2
                                        radius: 0
                                        color: LazerTheme.shade(LazerTheme.accentColor, LazerTheme.lightScheme ? 0.38 : 0.46)
                                    }
                                }

                                // The section can reach the rail while the rows remain
                                // clipped to the original moving body contour.
                                Item {
                                    width: parent.width
                                    y: root._interruptFraming
                                        ? root._interruptBodyFrameTop - root._interruptFrameTop : 0
                                    height: root._interruptFraming
                                        ? Math.max(0, root._interruptBodyFrameBottom
                                            - root._interruptBodyFrameTop) : parent.height
                                    clip: root._interruptFraming

                                    // The arriving hover body owns pointer and dismiss actions.
                                    BarPopupActions {
                                        id: popupActions
                                        objectName: "popupActions"
                                        z: 1
                                        visible: root.currentIntent !== null && !root.incomingContext
                                        readonly property var paint: root.incomingPaint
                                        opacity: paint.opacity
                                        x: paint.x
                                        // Keep the tray catcher inside its ancestors at rest.
                                        // The tray paints its primary column at a fixed width.
                                        width: actionKind === "tray" && !root.contentBodiesDisplaced
                                            ? parent.width : paint.width
                                        height: implicitHeight
                                        // The arriving body is placed where it will
                                        // REST - the frame reveals it - instead of
                                        // riding a reveal translate that leaves it
                                        // hundreds of pixels above the viewport.
                                        y: root._interruptFraming
                                                ? root._interruptRestBodyTop - root._interruptBodyFrameTop
                                                : (root.direction === "up" ? parent.height - height : 0)
                                        actionKind: root.incomingContext ? "context"
                                               : (root.currentIntent ? (root.currentIntent.actionKind || "") : "")
                                        payload: root.currentIntent ? root.currentIntent.payload : null
                                        onDismissRequested: root.dismissAnimated()
                                    }

                                    // The leaving hover body is visual only.
                                    BarPopupActions {
                                        id: popupActionsOutgoing
                                        objectName: "popupActionsOutgoing"
                                        z: 0
                                        readonly property var paint: root.outgoingPaint
                                        opacity: paint.opacity
                                        visible: root.exchangeMounted && !root.outgoingContext
                                        enabled: false
                                        x: paint.x
                                        width: paint.width
                                        height: implicitHeight
                                        // The leaving body keeps the rows it already
                                        // exposed and nothing else: pinned against the
                                        // frame, which is the only thing that cuts it
                                        // on the way out.
                                        y: root._interruptFraming
                                                ? root._interruptBodyTop - root._interruptBodyFrameTop
                                                : (root.direction === "up" ? parent.height - height : 0)
                                        actionKind: root.outgoingContext ? "context"
                                               : (root._transitionOutgoingIntent
                                                   ? (root._transitionOutgoingIntent.actionKind || "") : "")
                                        payload: root._transitionOutgoingIntent
                                               ? root._transitionOutgoingIntent.payload : null
                                    }

                                    // The arriving context menu owns its page controls.
                                    BarContextPopupActions {
                                        id: contextPopupActions
                                        objectName: "contextPopupActions"
                                        z: 1
                                        readonly property var paint: root.incomingPaint
                                        opacity: paint.opacity
                                        x: paint.x
                                        width: paint.width
                                        height: implicitHeight
                                        y: root._interruptFraming
                                                ? root._interruptRestBodyTop - root._interruptBodyFrameTop
                                                : (root.direction === "up" ? parent.height - height : 0)
                                        visible: root.incomingContext
                                        actionKind: root.incomingContext ? "context" : ""
                                        widgetId: root.currentIntent ? (root.currentIntent.widgetId || "") : ""
                                        instanceKey: root.currentIntent ? (root.currentIntent.instanceKey || "") : ""
                                        section: root.currentIntent ? (root.currentIntent.section || "center") : "center"
                                        hasSettings: root.currentIntent ? root.currentIntent.hasSettings === true : false
                                        layoutMode: root.currentIntent ? root.currentIntent.layoutMode === true : false
                                        availableWidgets: root.currentIntent ? (root.currentIntent.availableWidgets || []) : []
                                        payload: root.currentIntent ? root.currentIntent.payload : null
                                        onActionRequested: action => {
                                            if (action === "close" || action === "toggleLayoutMode")
                                                root.requestAnimatedClose()
                                        }
                                    }

                                    // A leaving context menu retains its own action rows.
                                    BarContextPopupActions {
                                        objectName: "contextPopupActionsOutgoing"
                                        z: 0
                                        readonly property var paint: root.outgoingPaint
                                        opacity: paint.opacity
                                        visible: root.exchangeMounted && root.outgoingContext
                                        enabled: false
                                        x: paint.x
                                        width: paint.width
                                        height: implicitHeight
                                        y: root._interruptFraming
                                                ? root._interruptBodyTop - root._interruptBodyFrameTop
                                                : (root.direction === "up" ? parent.height - height : 0)
                                        actionKind: root.outgoingContext ? "context" : ""
                                        widgetId: root._transitionOutgoingIntent
                                               ? (root._transitionOutgoingIntent.widgetId || "") : ""
                                        instanceKey: root._transitionOutgoingIntent
                                               ? (root._transitionOutgoingIntent.instanceKey || "") : ""
                                        section: root._transitionOutgoingIntent
                                               ? (root._transitionOutgoingIntent.section || "center") : "center"
                                        hasSettings: root._transitionOutgoingIntent
                                               ? root._transitionOutgoingIntent.hasSettings === true : false
                                        layoutMode: root._transitionOutgoingIntent
                                               ? root._transitionOutgoingIntent.layoutMode === true : false
                                        availableWidgets: root._transitionOutgoingIntent
                                               ? (root._transitionOutgoingIntent.availableWidgets || []) : []
                                        payload: root._transitionOutgoingIntent
                                               ? root._transitionOutgoingIntent.payload : null
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // The identity rail's halo, on the far side of the band's clip.
        //
        // A flash's halo is painted OUTSIDE its host, and `BarPopupIdentity` has
        // nowhere outside to paint: the rail is exactly as tall as the band
        // (`popupIdentityTransition`) that clips it, so every side of the halo was
        // cut away. This layer is the outside it was missing - a sibling of the
        // popup, above the band, still under the viewport's own clip, so the light
        // can spill over the header's edge into the body underneath without
        // reaching any part of the screen the popup does not own.
        //
        // Safe for the layout: `TwoLayerPopup` sizes its slots from THEIR
        // `childrenRect`, and nothing here is a child of either. The hosted halo is
        // positioned in this layer's coordinates (see `ClickFlash.haloOrigin`), so
        // an overlay that fills the viewport adds no geometry to any measurement.
        Item {
            id: identityHaloLayer
            objectName: "popupIdentityHaloLayer"
            anchors.fill: parent
            // Above `popupContainer`, which is where the whole popup is painted.
            z: 1
        }
    }
}
