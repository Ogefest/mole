import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// One way of narrowing an answer, with how many rows it covers: "Text in images
// 75". Checked means those rows are shown. A chip rather than a checkbox in a
// form, because it acts on what was found, at once, and says what it would
// take away before anybody clicks it. See MOLE-493 and MOLE-494.
AbstractButton {
    id: chip

    /// How many rows this covers. Shown beside the label, and kept while the chip
    /// is off so it says what switching it back on would bring.
    property int count: 0

    checkable: true
    focusPolicy: Qt.NoFocus
    hoverEnabled: true
    implicitHeight: Math.max(App.minimumTarget - 4, label.implicitHeight + 8)
    implicitWidth: label.implicitWidth + 20

    contentItem: Label {
        id: label
        text: chip.text + "  " + chip.count
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font.pixelSize: App.smallTextSize
        color: chip.checked ? App.colour.text : App.colour.textMuted
    }

    background: Rectangle {
        radius: height / 2
        color: chip.checked ? Qt.alpha(App.colour.accent, 0.18)
                            : (chip.hovered ? App.colour.hover : "transparent")
        border.color: chip.checked ? App.colour.accent : App.colour.border
        border.width: 1
    }
}
