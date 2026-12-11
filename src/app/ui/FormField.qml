import QtQuick
import QtQuick.Controls.Basic as Basic

// A one-line text field sized for a form: about as tall as the text it holds.
//
// The Material style's field is 56 px tall with 16 px of padding on every side,
// and its placeholder floats up onto the outline once there is text. That is a
// touch-screen field. A form of a dozen of them -- the search criteria behind
// More -- was a wall of large boxes holding 13 px of text each, and the only way
// to fit the wall was to set the boxes 6 px apart. See MOLE-496.
//
// **Built on the Basic field, not on Material's.** Material's height comes from
// its variant, which is one setting for the whole application, and its floating
// placeholder is placed from the style's own padding however the field's is set,
// so a field with less padding shows its placeholder somewhere its text is not.
// The Basic field draws nothing of its own that is worth keeping: its placeholder
// sits where the text will and goes when there is text, and the box is the one
// drawn here, from the palette.
Basic.TextField {
    id: field

    implicitWidth: 120
    implicitHeight: 30
    leftPadding: 8
    rightPadding: 8
    topPadding: 4
    bottomPadding: 4
    verticalAlignment: TextInput.AlignVCenter
    selectByMouse: true

    color: enabled ? App.colour.text : App.colour.textFaint
    placeholderTextColor: App.colour.textFaint
    selectionColor: App.colour.accent
    selectedTextColor: App.colour.window

    background: Rectangle {
        radius: 4
        color: "transparent"
        border.width: field.activeFocus ? 2 : 1
        border.color: field.activeFocus ? App.colour.accent
                    : field.hovered && field.enabled ? App.colour.textMuted
                    // The outline a picker beside it draws, which is the style's
                    // hint colour: the palette's border is a divider's, and a
                    // field in it was fainter than its neighbours.
                    : App.colour.textFaint
    }
}
