pragma Singleton
import QtQuick

// Route right system sidebar activation to the owning output and target page.
QtObject {
    signal openRequested(string screenName, var opener, string page)

    function requestOpen(screenName, opener, page) {
        var target = page == null || String(page) === "" ? "notifications" : String(page)
        openRequested(String(screenName || ""), opener || null, target)
    }
}
