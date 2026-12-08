pragma Singleton
import QtQuick

// Route bell activation to the owning output and remember its focus target.
QtObject {
    signal openRequested(string screenName, var opener)

    function requestOpen(screenName: string, opener: var): void {
        openRequested(screenName, opener)
    }
}
