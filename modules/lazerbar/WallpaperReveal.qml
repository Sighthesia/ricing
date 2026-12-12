pragma ComponentBehavior: Bound

import QtQuick
import "WallpaperReveal.js" as RevealLogic

// The incoming image is decoded once, sampled in the host's fill mode and
// promoted in place. The fragment shader clips that texture to the disc,
// without redrawing a full-screen mask or a second white layer each frame.
Item {
    id: root

    // Incoming wallpaper path, for a host that has no decoded slot to lend. The
    // host clears it once the reveal is handed over. Ignored while `sourceItem`
    // is set, because then the host owns the source.
    property string source: ""
    // A wallpaper image the host already owns and already decoded, lent to the
    // mask so a switch never decodes the same wallpaper twice. It must be a
    // sibling in the same scene graph, kept unpainted (the mask samples it into
    // a texture) and never assigned a source by this component.
    property Item sourceItem: null
    // Boot can decode off the GUI path before the reveal starts; live swaps keep
    // this false so their synchronous handover contract remains unchanged. Only
    // applies to the private image; a lent slot is decoded by its own host.
    property bool asynchronous: false
    // Wallpaper display mode, mirrored from the host so the revealed pixels
    // match the settled wallpaper.
    property int fillMode: Image.PreserveAspectCrop
    // Circle centre, in this item's coordinates.
    property point origin: Qt.point(0, 0)
    // Current circle radius in pixels; 0 means nothing is revealed.
    property real radius: 0
    // Radius that covers the whole surface from `origin`.
    readonly property real coverRadius: RevealLogic.coverRadius(root.origin.x, root.origin.y, root.width, root.height)
    // Whatever the mask samples: the host's slot when it lends one, otherwise
    // the private image. `var` because the private image is what makes the
    // fallback type-safe, and the contract is the `status` field either way.
    readonly property var effectiveSourceItem: root.sourceItem ? root.sourceItem : nextWallpaper
    // A decoded incoming wallpaper is what the host waits for before growing.
    readonly property bool imageReady: root.effectiveSourceItem
        && root.effectiveSourceItem.status === Image.Ready
    readonly property bool imageFailed: root.effectiveSourceItem
        && root.effectiveSourceItem.status === Image.Error

    // Incoming wallpaper, decoded offstage and never painted directly: the mask
    // samples it into a texture instead. Empty whenever the host lends a slot,
    // so the wallpaper is decoded exactly once per switch.
    Image {
        id: nextWallpaper
        anchors.fill: parent
        source: root.sourceItem ? "" : root.source
        fillMode: root.fillMode
        asynchronous: root.asynchronous
        cache: false
        visible: false
    }

    // Capture the incoming slot in its real fill mode. It stays static
    // while the reveal grows; the mask needs no full-screen render target.
    ShaderEffectSource {
        id: wallpaperTexture
        visible: false
        sourceItem: root.radius > 0 ? root.effectiveSourceItem : null
    }

    // Only shade the part of the screen touched by the disc.
    ShaderEffect {
        visible: root.radius > 0
        property var source: wallpaperTexture
        property real radius: root.radius
        property point origin: root.origin
        property size extent: Qt.size(width, height)
        property point offset: Qt.point(x, y)
        property size viewport: Qt.size(root.width, root.height)
        x: Math.max(0, Math.floor(origin.x - radius - 1))
        y: Math.max(0, Math.floor(origin.y - radius - 1))
        width: Math.max(0, Math.min(root.width, Math.ceil(origin.x + radius + 1)) - x)
        height: Math.max(0, Math.min(root.height, Math.ceil(origin.y + radius + 1)) - y)
        fragmentShader: Qt.resolvedUrl("wallpaper.frag.qsb")
    }
}
