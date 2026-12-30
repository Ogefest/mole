import QtQuick

// What a popup is painted on: the panel colour, and a hairline to say where it ends.
//
// The Material style paints the ground of every popup through a layer effect that also
// casts its shadow, and a layer effect is a shader. Where the scene is drawn without a
// GPU -- a virtual machine, a remote desktop, every picture in the guide -- it is not
// drawn at all, and whatever is underneath reads straight through the entries. Setting
// `Material.background` does not help: that is the colour of the ground nobody sees. A
// plain rectangle is drawn by every renderer there is, and the hairline is what the
// shadow was for. Both from the palette, see ADR-0074.
//
// ui/MoleMenu.qml, ui/Picker.qml and ui/Toast.qml have it already; a Popup written in
// place names it as its `background`. A dialog has a shape of its own and says it in
// ui/MoleDialog.qml. See MOLE-552 and MOLE-559.
Rectangle {
    color: App.colour.panel
    border.color: App.colour.border
    border.width: 1
    radius: 4
}
