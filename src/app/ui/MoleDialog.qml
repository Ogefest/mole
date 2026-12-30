import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Every dialog in Mole, so that none of them can be missing a line.
//
// **Nineteen dialogs pasted the same nine lines** -- the panel ground, both
// overlay veils, `modal`, `focus`, `anchors.centerIn`, a width, and six lines of
// comment explaining the first three. Three CMake greps stand in for the
// component that makes the omission impossible, and those greps exist because the
// paste was forgotten three times.
//
// The placement drifted with it, too: six dialogs centred on `parent` -- the tab
// body, which excludes the sidebar and, with the terminal panel open, the lower
// third of the window -- and nine on `Overlay.overlay`. Four fixed a width with
// no clamp at 520 px while five clamped, so a narrow window cut one dialog off
// and not the next.
//
// What a dialog still says for itself: its title, its footer's accept text, what
// it holds, and what happens when it is accepted. See MOLE-398.
Dialog {
    id: base

    /// How wide, at most. Clamped to the window so a narrow one is never cut off.
    property int preferredWidth: 400

    // A dialog sits on the panel ground, said here rather than inherited: the
    // window no longer hands one down. See ADR-0074.
    Material.background: App.colour.panel

    // **One ground, painted here, and the title and the footer painted on it.**
    //
    // The style draws a dialog in three pieces: the ground through a layer effect
    // that also casts the shadow, and a band each behind the title and the footer
    // with corners of its own. A layer effect is a shader, so where the scene is
    // drawn without a GPU -- a virtual machine, a remote desktop, every picture in
    // the guide -- the ground was not there at all: two bands, and the listing
    // readable through everything between them. A plain rectangle is drawn by every
    // renderer there is. The hairline is what the shadow was for, which is saying
    // where the dialog ends. See MOLE-552.
    background: Rectangle {
        radius: 12
        color: App.colour.panel
        border.color: App.colour.border
    }
    // The title keeps the style's size and margins and gives up only its band. The
    // footer gives up its own in ConfirmButtons, which every dialog here uses.
    Binding {
        target: base.header
        property: "background"
        value: null
    }

    // Dimmed rather than washed out: Qt's Material dark theme dims with
    // near-white at sixty percent. See ui/DimVeil.qml and MOLE-128.
    Overlay.modal: DimVeil {}
    Overlay.modeless: DimVeil {}

    modal: true
    // Without this the popup never becomes a focus scope, so nothing inside it
    // can take the keyboard and Tab walks the window behind instead.
    focus: true

    // On the window's overlay rather than on whatever declared it: centred on a
    // parent, a dialog lands in the middle of the tab body -- which is not the
    // middle of the window once there is a sidebar, and is a third of the way up
    // it with the terminal panel open.
    anchors.centerIn: Overlay.overlay
    width: Math.min(preferredWidth, Overlay.overlay ? Overlay.overlay.width - 48 : preferredWidth)
}
