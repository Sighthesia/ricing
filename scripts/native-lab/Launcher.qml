import QtQuick
import Quickshell
import Quickshell.Wayland
import "modules/lazerbar" as L
import "services" as S

// Isolated baseline: no service hosts, same fixed window and top reservation.
ShellRoot {
    PanelWindow {
        id: win

        color: "transparent"
        implicitWidth: screen.width
        implicitHeight: screen.height - 48
        exclusionMode: ExclusionMode.Ignore
        margins.top: 48
        WlrLayershell.namespace: "afloat-launcher"
        WlrLayershell.keyboardFocus: launch.host.phase === "closed" ? WlrKeyboardFocus.None : WlrKeyboardFocus.Exclusive

        anchors {
            top: true
            left: true
        }

        L.OverlayCoordinator {
            id: coord

            onOpenRequested: (owner, target) => {
                return launch.host.openRoute(target, null);
            }
            onCloseRequested: launch.host.close()
        }

        L.LauncherSurface {
            id: launch

            anchors.fill: parent
            coordinator: coord
            session: S.LauncherService
            sessionService: S.SessionService
            Component.onCompleted: S.LauncherService.primeApps()
        }
        // Sample state at swaps, not a claim about compositor presentation.

        Connections {
            function onFrameSwapped() {
                const p = launch.launcherPage;
                const h = launch.host;
                if (h.phase === "closed")
                    return;
                const w = win.contentItem.Window.window;
                const focused = w.active && !!p && p.searchField.activeFocus;
                const count = S.LauncherService.displayPool.length;
                let shown = 0;
                // Count actual titles intersecting the moving view and its host.
                if (p && count && h.phase !== "closing") {
                    const view = p.resultsView;
                    const bounds = view.mapToItem(win.contentItem, 0, 0, view.width, view.height);
                    for (let i = 0; i < Math.min(p.rowSlotCount, 16); ++i) {
                        const row = view.resultAt(i);
                        if (!row || !row.result || !row.visible || row.opacity <= 0 || !row.titleItem.visible)
                            continue;
                        const title = row.titleItem;
                        const r = title.mapToItem(win.contentItem, 0, 0, title.width, title.height);
                        if (r.y + r.height > Math.max(0, bounds.y) && r.y < Math.min(win.height, bounds.y + bounds.height)
                                && r.x + r.width > 0 && r.x < win.width)
                            ++shown;
                    }
                }
                console.log("swap", Date.now(), h.phase, h.waveProgress, h.bodyProgress,
                            focused, count, p ? p.rowSlotCount : 0, launch.firstViewportReady, shown);
            }

            target: win.contentItem.Window.window
        }

        mask: Region {
            item: launch.inputItem
        }

    }

}
