import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Every menu in Mole, so that none of them can be missing its ground or its veil.
//
// The application menu drew a ground of its own and the two menus written later did
// not, so without a GPU their entries floated over the listing -- see
// ui/PopupGround.qml. What a menu still says for itself is its entries and how wide it
// has to be. See MOLE-559.
Menu {
    background: PopupGround {
        implicitWidth: 220
        radius: 2
    }

    // Dimmed rather than washed out: Qt's Material dark theme dims with
    // near-white at sixty percent. See ui/DimVeil.qml and MOLE-128.
    Overlay.modal: DimVeil {}
    Overlay.modeless: DimVeil {}
}
