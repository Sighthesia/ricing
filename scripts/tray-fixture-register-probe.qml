import QtQuick
import Quickshell
import Quickshell.Services.SystemTray

ShellRoot {
    Timer {
        property int tick: 0
        interval: 20
        repeat: true
        running: true
        onTriggered: {
            ++tick
            const rows = SystemTray.items.values
            console.log("SNI_ITEMS", tick, rows.length,
                rows.map(item => item.title + ":" + item.hasMenu).join(","))
            if (tick >= 100) Qt.quit()
        }
    }
}
