pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Services.Notifications

// Receive D-Bus notifications and maintain a popup queue (auto-dismiss).
Singleton {
    id: root

    property bool dndEnabled: SettingsService.notifications.dnd
    property ListModel popupList: ListModel {}
    property ListModel historyList: ListModel {}
    property ListModel stickyList: ListModel {}
    property int unreadCount: 0
    property int historyRevision: 0
    property int _popupHolders: 0
    readonly property bool popupSuppressed: root._popupHolders > 0
    property int stickyCarouselIndex: 0
    property bool summaryDismissed: false
    property string latestAppName: ""
    property string latestSummary: ""
    property string latestBody: ""
    property string latestIcon: ""
    property string latestOpencodeId: ""
    property string latestOpencodeAppName: ""
    property string latestOpencodeSummary: ""
    property string latestOpencodeBody: ""
    property string latestOpencodeIcon: ""
    property bool latestOpencodeSticky: false

    readonly property int maxHistoryEntries: 120
    readonly property int messageCount: historyList.count
    readonly property int stickyCount: stickyList.count
    // Export one normalized placement contract for notification hosts.
    readonly property string notificationPosition: {
        const value = String(SettingsService.notifications.position || "top-right")
        return ["top-left", "top-right", "bottom-left", "bottom-right"].indexOf(value) >= 0
                ? value : "top-right"
    }
    readonly property bool notificationTop: notificationPosition.indexOf("top-") === 0
    readonly property bool notificationBottom: !notificationTop
    readonly property bool notificationLeft: notificationPosition.indexOf("-left") >= 0
    readonly property bool notificationRight: !notificationLeft

    // NotificationUrgency values (Quickshell.Services.Notifications): Low=0,
    // Normal=1, Critical=2. Anything else — synthetic notices carry no
    // urgency — is Normal.
    readonly property int urgencyLow: 0
    readonly property int urgencyNormal: 1
    readonly property int urgencyCritical: 2

    function _urgencyOf(n) {
        const value = Number(n ? n.urgency : undefined)
        return value === root.urgencyLow || value === root.urgencyCritical
            ? value : root.urgencyNormal
    }

    // Live popup dwell for one urgency level, in ms; 0 means never
    // auto-dismiss (the critical default). Read live so a settings change
    // applies to cards already on screen, matching the old single timeout.
    function popupTimeoutMs(urgency) {
        const level = urgency === root.urgencyLow || urgency === root.urgencyCritical
            ? urgency : root.urgencyNormal
        const settings = SettingsService.notifications
        const raw = level === root.urgencyLow ? settings.timeoutLow
            : level === root.urgencyCritical ? settings.timeoutCritical
            : settings.timeout
        const ms = Number(raw)
        if (isFinite(ms))
            return Math.max(0, ms)
        return level === root.urgencyLow ? 3000
            : level === root.urgencyCritical ? 0 : 5000
    }

    // Make room under the max-visible cap before a new popup appends. A
    // never-expire card (critical at timeout 0) is preserved: evict the
    // oldest expirable card first, and only fall back to the oldest overall
    // when every showing card is pinned forever.
    function makeRoomForPopup() {
        if (root.popupList.count < SettingsService.notifications.maxVisible)
            return
        for (let i = 0; i < root.popupList.count; ++i) {
            const entry = root.popupList.get(i)
            if (root.popupTimeoutMs(entry.urgency) > 0) {
                root.removeNotification(entry.notifId)
                return
            }
        }
        root.removeNotification(root.popupList.get(0).notifId)
    }

    // Fired once per expiring popup so hosts can play the exit animation;
    // the entry is removed only when the host reports back via dismissPopup.
    signal popupCloseRequested(string notifId)

    // Ids whose exit animation has been requested but not completed yet,
    // mapped to the timestamp the request was issued.
    property var _animatingOut: ({})

    // Live Notification objects kept alive (tracked) so popup action buttons
    // can invoke them long after the D-Bus callback returned.
    property var _trackedNotifications: ({})

    // Action handlers for shell-synthesized notifications (no D-Bus object to
    // invoke): notifId -> { identifier: function }. Registered by the owning
    // service beside its recordNotification() call; dropped with the history
    // row so a closed notice can never fire again.
    property var _syntheticActions: ({})

    // Remove transient popups from one deterministic timer owned by the service.
    property Timer popupExpiryTimer: Timer {
        interval: 250
        running: true
        repeat: true
        onTriggered: {
            const now = Date.now()
            for (let i = root.popupList.count - 1; i >= 0; --i) {
                const entry = root.popupList.get(i)
                const id = String(entry.notifId)
                if (root._animatingOut[id] !== undefined)
                    continue
                // Per-urgency dwell; 0 never expires (entries without an
                // urgency role, e.g. calendar popups, count as Normal).
                const timeout = root.popupTimeoutMs(entry.urgency)
                if (timeout > 0 && now - Number(entry.timestamp || 0) >= timeout) {
                    root._animatingOut[id] = now
                    root.popupCloseRequested(id)
                }
            }
            // Fallback: hosts without a live delegate must not leak entries.
            for (const id in root._animatingOut) {
                if (now - root._animatingOut[id] > 1500) {
                    delete root._animatingOut[id]
                    root.removeNotification(id)
                }
            }
        }
    }

    function _normalizedSourceName(appName) {
        return (appName || "").toLowerCase()
    }

    function _defaultStickyForSource(appName) {
        return root._normalizedSourceName(appName) === "opencode"
    }

    function _findHistoryIndex(notifId) {
        const key = String(notifId)
        for (let i = 0; i < historyList.count; i++) {
            if (String(historyList.get(i).notifId) === key)
                return i
        }

        return -1
    }

    function _findStickyIndex(notifId) {
        for (let i = 0; i < stickyList.count; i++) {
            if (stickyList.get(i).notifId === notifId)
                return i
        }

        return -1
    }

    function currentStickyNotification() {
        if (stickyList.count <= 0)
            return null

        const index = Math.max(0, Math.min(stickyCarouselIndex, stickyList.count - 1))
        return stickyList.get(index)
    }

    function latestNotification() {
        if (historyList.count <= 0)
            return null

        return historyList.get(0)
    }

    function advanceStickyCarousel() {
        if (stickyList.count <= 1)
            return

        stickyCarouselIndex = (stickyCarouselIndex + 1) % stickyList.count
    }

    function setStickyCarouselIndex(index) {
        if (stickyList.count <= 0) {
            stickyCarouselIndex = 0
            return
        }

        stickyCarouselIndex = Math.max(0, Math.min(stickyList.count - 1, index))
    }

    function _refreshDerivedState() {
        const latest = root.latestNotification()
        latestAppName = latest ? (latest.appName || "") : ""
        latestSummary = latest ? (latest.summary || "") : ""
        latestBody = latest ? (latest.body || "") : ""
        latestIcon = latest ? (latest.icon || "") : ""

        const currentSticky = root.currentStickyNotification()
        const currentStickyId = currentSticky ? currentSticky.notifId : ""

        stickyList.clear()
        for (let i = 0; i < historyList.count; i++) {
            const entry = historyList.get(i)
            if (entry.sticky) {
                stickyList.append({
                    notifId: entry.notifId,
                    appName: entry.appName || "",
                    sourceName: entry.sourceName || "",
                    summary: entry.summary || "",
                    body: entry.body || "",
                    icon: entry.icon || "",
                    timestamp: entry.timestamp || 0,
                    urgency: root._urgencyOf(entry),
                    read: !!entry.read,
                    sticky: !!entry.sticky,
                    defaultSticky: !!entry.defaultSticky
                })
            }
        }

        if (stickyList.count <= 0) {
            stickyCarouselIndex = 0
        } else if (currentStickyId !== "") {
            const retainedIndex = root._findStickyIndex(currentStickyId)
            stickyCarouselIndex = retainedIndex >= 0 ? retainedIndex : Math.min(stickyCarouselIndex, stickyList.count - 1)
        } else {
            stickyCarouselIndex = Math.min(stickyCarouselIndex, stickyList.count - 1)
        }

        for (let i = 0; i < historyList.count; i++) {
            const entry = historyList.get(i)

            if (root._normalizedSourceName(entry.appName) === "opencode") {
                latestOpencodeId = entry.notifId || ""
                latestOpencodeAppName = entry.appName || ""
                latestOpencodeSummary = entry.summary || ""
                latestOpencodeBody = entry.body || ""
                latestOpencodeIcon = entry.icon || ""
                latestOpencodeSticky = !!entry.sticky
                return
            }
        }

        latestOpencodeId = ""
        latestOpencodeAppName = ""
        latestOpencodeSummary = ""
        latestOpencodeBody = ""
        latestOpencodeIcon = ""
        latestOpencodeSticky = false
    }

    function _appendHistoryEntry(entry) {
        if (historyList.count >= maxHistoryEntries) {
            const removed = historyList.get(historyList.count - 1)
            if (removed && !removed.read && unreadCount > 0)
                unreadCount -= 1
            historyList.remove(historyList.count - 1)
        }

        historyList.insert(0, entry)
        unreadCount += 1
        _refreshDerivedState()
        historyRevision += 1
    }

    function _updateHistoryEntry(index, entry) {
        historyList.setProperty(index, "appName", entry.appName)
        historyList.setProperty(index, "summary", entry.summary)
        historyList.setProperty(index, "body", entry.body)
        historyList.setProperty(index, "icon", entry.icon)
        historyList.setProperty(index, "timestamp", entry.timestamp)
        historyList.setProperty(index, "urgency", entry.urgency)
        historyList.setProperty(index, "read", entry.read)
        historyList.setProperty(index, "sticky", entry.sticky)
        historyList.setProperty(index, "sourceName", entry.sourceName)
        historyList.setProperty(index, "defaultSticky", entry.defaultSticky)
        historyList.setProperty(index, "actionsText", entry.actionsText || "")
        _refreshDerivedState()
        historyRevision += 1
    }

    function recordNotification(n) {
        summaryDismissed = false

        const sourceName = root._normalizedSourceName(n.appName || n.desktopEntry || "")
        const entry = {
            notifId: n.id,
            appName: n.appName || n.desktopEntry || "",
            sourceName: sourceName,
            summary: n.summary || "",
            body: n.body || "",
            icon: n.appIcon || n.image || "",
            timestamp: Date.now(),
            urgency: root._urgencyOf(n),
            read: false,
            sticky: root._defaultStickyForSource(sourceName),
            defaultSticky: root._defaultStickyForSource(sourceName),
            // Only explicit synthetic actions ride the history row; a real
            // D-Bus notification's actions stay on its popup (see _server).
            actionsText: typeof n.actionsText === "string" ? n.actionsText : ""
        }

        const existingIndex = root._findHistoryIndex(entry.notifId)

        if (existingIndex >= 0) {
            const existing = historyList.get(existingIndex)
            entry.read = existing.read === undefined ? false : !!existing.read
            entry.sticky = existing.sticky === undefined ? entry.sticky : !!existing.sticky
            entry.defaultSticky = existing.defaultSticky === undefined ? entry.defaultSticky : !!existing.defaultSticky
            root._updateHistoryEntry(existingIndex, entry)
        } else {
            root._appendHistoryEntry(entry)
        }
    }

    function removeNotification(notifId) {
        const key = String(notifId)
        const tracked = root._trackedNotifications[key]
        if (tracked) {
            delete root._trackedNotifications[key]
            try {
                if (typeof tracked.dismiss === "function")
                    tracked.dismiss()
            } catch (err) {
                // The remote notification may already be gone; removal wins.
            }
        }

        root._dropPopup(key)
    }

    // Drop UI state without dismissing or untracking the remote notification.
    function _dropPopup(key) {
        delete root._animatingOut[key]
        for (let i = popupList.count - 1; i >= 0; --i) {
            if (String(popupList.get(i).notifId) === key)
                popupList.remove(i)
        }
    }

    // Expose the popup-specific dismissal contract used by notification hosts.
    function dismissPopup(notifId) {
        const key = String(notifId)
        // An exiting delegate can acknowledge after the center retired its toast.
        if (root._trackedNotifications[key])
            root.removeNotification(key)
        else
            root._dropPopup(key)
    }

    // Retire every transient toast without touching history. Each tracked remote
    // is closed so the sender sees the same end an expiry would give it.
    function dismissAllPopups() {
        const tracked = root._trackedNotifications
        root._trackedNotifications = ({})
        root._animatingOut = ({})
        root.popupList.clear()
        for (const id in tracked) {
            try {
                if (typeof tracked[id].dismiss === "function")
                    tracked[id].dismiss()
            } catch (err) {
                // A remote that already left still counts as retired here.
            }
        }
    }

    function holdPopups() {
        root._popupHolders += 1
    }

    function releasePopups() {
        root._popupHolders = Math.max(0, root._popupHolders - 1)
    }

    function removeHistory(notifId) {
        const key = String(notifId)
        delete root._syntheticActions[key]
        const tracked = root._trackedNotifications[key]
        if (tracked) {
            delete root._trackedNotifications[key]
            try {
                if (typeof tracked.dismiss === "function")
                    tracked.dismiss()
            } catch (err) {
                // The removed history row still wins over a remote already gone.
            }
        }
        root._dropPopup(key)
        const index = root._findHistoryIndex(key)
        if (index < 0)
            return

        if (!historyList.get(index).read)
            unreadCount = Math.max(0, unreadCount - 1)
        historyList.remove(index)
        _refreshDerivedState()
        historyRevision += 1
    }

    // Register the action handlers for one synthesized notification. The map
    // is keyed by action identifier, mirroring a D-Bus action's invoke().
    function registerSyntheticActions(notifId, actions) {
        root._syntheticActions[String(notifId)] = actions || ({})
    }

    // Fire one synthesized action; false when the notice or handler is gone.
    function invokeSyntheticAction(notifId, identifier) {
        const actions = root._syntheticActions[String(notifId)]
        const handler = actions ? actions[String(identifier)] : null
        if (typeof handler !== "function") {
            console.warn("[notifications] no synthetic action handler for", String(notifId), String(identifier))
            return false
        }
        handler()
        return true
    }

    // Invoke a tracked popup's D-Bus action by identifier, falling back to a
    // synthesized notice's registered handler; no-op when neither exists.
    function invokePopupAction(notifId, identifier) {
        const tracked = root._trackedNotifications[String(notifId)]
        if (!tracked) {
            root.invokeSyntheticAction(notifId, identifier)
            return
        }

        const actions = tracked.actions || []
        for (let i = 0; i < actions.length; ++i) {
            if (String(actions[i].identifier) === String(identifier)) {
                actions[i].invoke()
                return
            }
        }
    }

    function setSticky(notifId, sticky) {
        const index = root._findHistoryIndex(notifId)
        if (index < 0 || historyList.get(index).sticky === !!sticky)
            return

        historyList.setProperty(index, "sticky", !!sticky)
        _refreshDerivedState()
        historyRevision += 1
    }

    function clearStickyNotifications() {
        let changed = false

        for (let i = 0; i < historyList.count; i++) {
            const entry = historyList.get(i)
            if (!entry.sticky)
                continue

            historyList.setProperty(i, "sticky", false)
            changed = true
        }

        summaryDismissed = true
        stickyCarouselIndex = 0
        _refreshDerivedState()
        if (changed)
            historyRevision += 1
    }

    function toggleSticky(notifId) {
        const index = root._findHistoryIndex(notifId)
        if (index < 0)
            return

        root.setSticky(notifId, !historyList.get(index).sticky)
    }

    function markRead(notifId) {
        const index = root._findHistoryIndex(notifId)
        if (index < 0)
            return

        const entry = historyList.get(index)
        if (entry.read)
            return

        historyList.setProperty(index, "read", true)
        unreadCount = Math.max(0, unreadCount - 1)
        historyRevision += 1
    }

    // "All read" clears the history as well as the unread count: the user
    // expects the cards to leave the center, not just lose their unread mark.
    function clearHistory() {
        if (historyList.count <= 0 && popupList.count <= 0)
            return

        historyList.clear()
        root._syntheticActions = ({})
        unreadCount = 0
        stickyCarouselIndex = 0
        _refreshDerivedState()
        historyRevision += 1
        dismissAllPopups()
    }

    function markAllRead() {
        if (unreadCount <= 0)
            return

        for (let i = 0; i < historyList.count; i++) {
            if (!historyList.get(i).read)
                historyList.setProperty(i, "read", true)
        }

        unreadCount = 0
        historyRevision += 1
    }

    // Whether a history row exists at all. History is in-memory only, so a
    // caller persisting notification ids across restarts uses this to tell
    // "still there" from "the process restarted and the row is gone".
    function hasNotification(notifId) {
        return root._findHistoryIndex(notifId) >= 0
    }

    function latestNotificationForSource(sourceName) {
        const normalized = root._normalizedSourceName(sourceName)

        for (let i = 0; i < historyList.count; i++) {
            const entry = historyList.get(i)
            if (root._normalizedSourceName(entry.appName) === normalized)
                return entry
        }

        return null
    }

    property NotificationServer _server: NotificationServer {
        actionsSupported: true

        onNotification: n => {
            root.recordNotification(n)

            // Like DND: record it, show nothing, and let Quickshell retire the
            // untracked notification so no server object outlives its toast.
            if (root.popupSuppressed)
                return
            if (root.dndEnabled)
                return

            // Cap at configured max visible popups, sparing never-expire cards
            root.makeRoomForPopup()

            // Keep the Notification object alive so action buttons can invoke
            // it later; collect the human-readable actions for the card.
            n.tracked = true
            const popupActions = []
            for (let i = 0; i < n.actions.length; ++i) {
                const action = n.actions[i]
                if (String(action.text) !== "")
                    popupActions.push({
                        identifier: String(action.identifier),
                        text: String(action.text)
                    })
            }

            root._trackedNotifications[String(n.id)] = n
            root.popupList.append({
                notifId: n.id,
                appName: n.appName || "",
                summary: n.summary || "",
                body: n.body || "",
                icon: n.appIcon || n.image || "",
                timestamp: Date.now(),
                urgency: root._urgencyOf(n),
                // ListModel list roles read back unreliably; ship as JSON.
                actionsJson: JSON.stringify(popupActions)
            })
        }
    }
}
