import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Unpacking an archive, and the one thing worth asking: where.
//
// The default is a new folder beside the archive, named after it, so unpacking
// never scatters files into a folder that already holds others -- and when that
// folder is already there the suggestion moves on to `name (2)` rather than
// merging into it. The other choice is the folder open in the other pane, and
// that one is somebody choosing a destination, so it takes the copy's own
// question about what is already there. The work itself is the copy F5 runs.
// See MOLE-507.
MoleDialog {
    id: dialog
    objectName: "extractDialog"

    title: "Extract"
    preferredWidth: 480
    footer: ConfirmButtons {
        acceptText: "Extract"
        destructive: intoOtherPane.checked && conflictBox.currentValue === "overwrite"
        // A dialog with a field in it is typed into first; Return in the field
        // is what accepts it.
        keyboardOn: folderField.visible ? "none" : (destructive ? "reject" : "accept")
        acceptEnabled: dialog.plan.count > 0
                       && (intoOtherPane.checked || dialog.plan.count > 1 || folderField.text.trim().length > 0)
    }

    property var plan: ({ count: 0 })

    onAboutToShow: {
        plan = App.extractionPlan()
        beside.checked = true
        conflictBox.currentIndex = 0
        folderField.text = plan.folderName ? plan.folderName : ""
    }
    onOpened: if (folderField.visible) { folderField.forceActiveFocus(); folderField.selectAll() }

    onAccepted: App.extractSelection(intoOtherPane.checked, folderField.visible ? folderField.text : "",
                                     conflictBox.currentValue)

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        Label {
            objectName: "extractSubject"
            Layout.fillWidth: true
            font.pixelSize: App.textSize
            elide: Text.ElideMiddle
            text: dialog.plan.count === 1 ? dialog.plan.archiveName
                                          : dialog.plan.count + " archives"
        }

        RadioButton {
            id: beside
            objectName: "extractBeside"
            Layout.fillWidth: true
            checked: true
            text: dialog.plan.count === 1
                  ? "Into a new folder beside it, in " + (dialog.plan.besidePath || "")
                  : "Each into a new folder of its own, beside it"
        }

        TextField {
            id: folderField
            objectName: "extractFolderName"
            Layout.fillWidth: true
            Layout.leftMargin: 32
            visible: dialog.plan.count === 1 && beside.checked
            placeholderText: "Folder name"
            onAccepted: if (text.trim().length > 0) dialog.accept()
        }

        RadioButton {
            id: intoOtherPane
            objectName: "extractIntoOtherPane"
            Layout.fillWidth: true
            visible: !!dialog.plan.otherPanePath
            text: "Into the other pane, " + (dialog.plan.otherPanePath || "")
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 32
            visible: intoOtherPane.checked
            spacing: 8
            Label {
                text: "If a file is already there"
                font.pixelSize: 12
            }
            Picker {
                id: conflictBox
                objectName: "extractConflictStrategy"
                Layout.fillWidth: true
                font.pixelSize: 12
                textRole: "label"
                valueRole: "id"
                model: [
                    { id: "stop", label: "Stop and report it" },
                    { id: "skip", label: "Skip that file, extract the rest" },
                    { id: "overwrite", label: "Overwrite it" }
                ]
            }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: App.colour.textMuted
            font.pixelSize: App.smallTextSize
            text: "It runs in the background and can be cancelled from the jobs list."
        }
    }
}
