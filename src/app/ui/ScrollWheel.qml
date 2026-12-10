import QtQuick

// What one turn of the mouse wheel does, said once for every view in the
// application that scrolls.
//
// Left alone, a Flickable turns a notch into a flick velocity that is then
// decelerated, so how far a notch goes is a property of an animation rather than
// a distance anybody chose -- and a wheel that reports a notch in pieces, as most
// mice do and every wheel under Wayland does, moved a view next to nothing. Here a
// notch is a distance: `Qt.styleHints.wheelScrollLines` lines, where a line is the
// view's own (a line of the body text, a row of a list or a grid) and, in a view
// that has no lines of its own, a line of the application's text. A touchpad's
// pixelDelta is followed one pixel for one pixel. Both stop at the bounds. See
// MOLE-472, which made it for the previews, and MOLE-491, which made it the rule.
//
// Shift turns a vertical turn sideways, because a 1:1 image and an unwrapped
// source file both scroll that way and most mice have one wheel. A turn with Ctrl
// or Alt held is not this handler's: it is left to whatever else wants it.
//
// Only the wheel. Dragging, touch and kinetic flicking are the Flickable's own and
// are not touched.
//
// Declared inside the view's own block -- a ListView, a GridView, a TableView, a
// Flickable or a ScrollView -- it finds the view by itself, and a view with rows
// names its row:
//
//     ListView { ScrollWheel { lineHeight: App.listRowHeight } }
//
// tst_QmlConventions holds every scrolling view in the application to that, or
// to a comment above it starting `ScrollWheel: none` that says why not.
WheelHandler {
    id: wheel

    /// The view that moves: by default the one this is declared in, or the
    /// Flickable a ScrollView it is declared in scrolls with.
    property Flickable flickable: nearestFlickable(wheel.parent)

    function nearestFlickable(item) {
        for (let at = item; at; at = at.parent) {
            if (at instanceof Flickable)
                return at
            if (at.contentItem && at.contentItem instanceof Flickable)
                return at.contentItem
        }
        return null
    }
    /// One line of this view, in pixels. A notch is wheelScrollLines of these.
    property real lineHeight: applicationText.lineSpacing

    /// Where a view with no lines of its own takes one from.
    readonly property FontMetrics applicationText: FontMetrics { font: Qt.application.font }

    // What was asked for and not yet moved. A view that keeps its content on
    // whole pixels -- a ScrollView's does -- rounds a step of 0.4 px to nothing,
    // and a wheel with a fine step sends nothing but such steps: without this the
    // smoothest mice would not scroll at all. Reset at a bound, where the rest of
    // the turn has nowhere to go.
    property real pendingX: 0
    property real pendingY: 0

    // Nothing is moved by the handler's own machinery: onWheel does the moving,
    // so the distance is the one computed below and not a property animation's.
    target: null
    // A touchscreen has no wheel, and a drag on one is the Flickable's.
    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad

    onWheel: function(event) {
        const view = wheel.flickable
        if (!view || (event.modifiers & (Qt.ControlModifier | Qt.AltModifier))) {
            event.accepted = false
            return
        }

        // A touchpad says how far in pixels, and that is followed exactly. A wheel
        // says how far it turned, in eighths of a degree, and 120 is one notch.
        const exact = event.pixelDelta.x !== 0 || event.pixelDelta.y !== 0
        const notch = Qt.styleHints.wheelScrollLines * Math.max(1, wheel.lineHeight) / 120
        let dx = exact ? event.pixelDelta.x : event.angleDelta.x * notch
        let dy = exact ? event.pixelDelta.y : event.angleDelta.y * notch
        if ((event.modifiers & Qt.ShiftModifier) && dx === 0) {
            dx = dy
            dy = 0
        }

        // Only an axis the view can actually move along is taken. A turn the view
        // has no room for is handed on, so a viewer inside something else that
        // scrolls does not swallow it.
        const roomY = view.contentHeight + view.topMargin + view.bottomMargin > view.height
        const roomX = view.contentWidth + view.leftMargin + view.rightMargin > view.width
        const movesY = dy !== 0 && roomY
        const movesX = dx !== 0 && roomX
        if (!movesY && !movesX) {
            event.accepted = false
            return
        }

        // A flick still running from a drag would carry on from wherever this
        // puts the view, and the turn would land somewhere else.
        view.cancelFlick()
        if (movesY) {
            const top = view.originY - view.topMargin
            const bottom = view.originY + view.contentHeight + view.bottomMargin - view.height
            const wanted = view.contentY - dy + wheel.pendingY
            const landed = Math.max(top, Math.min(wanted, bottom))
            view.contentY = landed
            wheel.pendingY = landed === wanted ? wanted - view.contentY : 0
        }
        if (movesX) {
            const left = view.originX - view.leftMargin
            const right = view.originX + view.contentWidth + view.rightMargin - view.width
            const wanted = view.contentX - dx + wheel.pendingX
            const landed = Math.max(left, Math.min(wanted, right))
            view.contentX = landed
            wheel.pendingX = landed === wanted ? wanted - view.contentX : 0
        }
        event.accepted = true
    }
}
