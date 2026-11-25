import QtQuick
import Quickshell
import Quickshell.Services.SystemTray
import "modules/bar" as Bar

ShellRoot {
    id: root
    Bar.BarPopupHost { id: host; screen: Quickshell.screens[0] }

    function probeEntry() {
        const entries = SystemTray.items.values
        let item = null
        for (let i = 0; i < entries.length; ++i) {
            const candidate = entries[i]
            if (candidate.title.indexOf("Probe tray A") === 0) {
                item = candidate
                break
            }
        }
        if (!item || !item.menu)
            return null
        return item
    }

    Timer {
        property int ticks: 0
        interval: 16
        running: true
        repeat: true
        onTriggered: {
            ++ticks
            const item = root.probeEntry()
            if (!item)
                return
            const tray = host.popupActions && host.popupActions.trayMenuContent
            if (!tray) return
            if (!host.open) {
                host.widgetHovered = true
                host.showIntent({ kind: "hover", widgetId: "fixture-tray",
                    instanceKey: "fixture-tray", actionKind: "tray",
                    title: "Isolated tray probe", anchorX: 744, barPosition: "top",
                    payload: { trayItem: item, menuHandle: item.menu } })
            }
            if (tray.submenuPhase === "closed") {
                for (let i = 0; i < tray.entryModel.length; ++i) {
                    const entry = tray.entryModel[i]
                    if (entry && entry.text === "Network" && entry.hasChildren) {
                        // Resolve the rendered delegate using its model identity.
                        let anchor = null
                        for (let r = 0; r < tray.menuFlick.contentItem.children.length; ++r) {
                            const section = tray.menuFlick.contentItem.children[r]
                            if (!section || section.objectName !== "trayMenuSection") continue
                            for (let s = 0; s < section.children.length; ++s) {
                                const column = section.children[s]
                                if (!column || column.objectName !== "trayMenuSectionColumn") continue
                                for (let k = 0; k < column.children.length; ++k) {
                                    const candidate = column.children[k]
                                    if (candidate && candidate.objectName === "trayMenuRow"
                                            && candidate.modelData === entry) anchor = candidate
                                }
                            }
                        }
                        tray.openSubmenu(entry, anchor)
                        break
                    }
                }
            }
            const sections = tray.submenuSections || []
            const rows = sections.reduce((count, section) => count + section.length, 0)
            if (tray.submenuPhase === "open" && rows > 0) {
                console.log("ISOLATED_TRAY_FIXTURE_READY", JSON.stringify({
                    title: String(item.title), primaryRows: tray.liveCount,
                    submenuRows: rows,
                    submenuTitle: tray.submenuShownEntry?.text || "unknown" }))
                Qt.quit()
                return
            }
            if (ticks > 120) {
                console.error("ISOLATED_TRAY_FIXTURE_TIMEOUT", JSON.stringify({
                    registered: SystemTray.items.values.length,
                    title: item.title, liveCount: tray.liveCount,
                    submenuPhase: tray.submenuPhase, submenuRows: rows }))
                Qt.exit(1)
            }
        }
    }
}
