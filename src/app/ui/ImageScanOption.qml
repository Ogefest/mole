import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One of the two ticks that make a scan read images: the text in them, or what
// they show. Off unless chosen, and the cost said under it before anything runs --
// in images and minutes rather than adjectives -- with the model it needs and a
// button to fetch it. Nothing downloads because the box was ticked: the button is
// the consent. See MOLE-479.
//
// Present and disabled where this build cannot read images at all, rather than
// hidden, so somebody reading the guide finds what it describes.
ColumnLayout {
    id: option

    property var controller: null
    /// "image-text" or "image-search", as the manifest names roles.
    property string role: ""
    property string text: ""
    /// objectName prefix for the parts a test finds: <prefix>Toggle, Cost,
    /// Model, Download.
    property string namePrefix: ""
    /// The folder the scan is about to read, for the count of its images.
    property string folderUri: ""
    property bool checked: false
    signal toggled(bool checked)

    spacing: 2

    readonly property bool available: controller ? controller.visionAvailable === true : false
    // Asked again whenever a model arrives, goes, or moves: modelsRevision is in
    // the expression for that reason only.
    readonly property var line: controller && option.checked && option.available
                                ? (controller.modelsRevision, controller.imageScanLine(option.role, option.folderUri))
                                : ({})

    CheckBox {
        objectName: option.namePrefix + "Toggle"
        text: option.text
        font.pixelSize: App.secondaryTextSize
        enabled: option.available
        checked: option.checked && option.available
        onToggled: option.toggled(checked)
    }

    Label {
        objectName: option.namePrefix + "Unavailable"
        Layout.fillWidth: true
        Layout.leftMargin: 32
        visible: !option.available
        wrapMode: Text.Wrap
        text: "Not available in this build"
        color: App.colour.textFaint
        font.pixelSize: App.smallTextSize
    }

    Label {
        objectName: option.namePrefix + "Cost"
        Layout.fillWidth: true
        Layout.leftMargin: 32
        visible: option.checked && option.available
        wrapMode: Text.Wrap
        text: option.line.cost || ""
        color: App.colour.textMuted
        font.pixelSize: App.smallTextSize
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 32
        visible: option.checked && option.available
                 && ((option.line.model || "").length > 0 || (option.line.downloading || "").length > 0)
        spacing: 8

        Label {
            objectName: option.namePrefix + "Model"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: (option.line.downloading || "").length > 0 ? option.line.downloading : (option.line.model || "")
            color: App.colour.textMuted
            font.pixelSize: App.smallTextSize
        }
        Button {
            objectName: option.namePrefix + "Licence"
            visible: (option.line.licenceUrl || "").length > 0 && (option.line.downloading || "").length === 0
            text: "Licence"
            flat: true
            font.pixelSize: App.smallTextSize
            onClicked: if (option.controller) option.controller.openModelLicence(option.role)
        }
        Button {
            objectName: option.namePrefix + "Download"
            visible: option.line.canDownload === true
            text: "Download"
            font.pixelSize: App.smallTextSize
            onClicked: if (option.controller) option.controller.downloadModel(option.role)
        }
    }
}
