import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Asking for the password of an encrypted archive.
//
// The shape of UnlockDialog on purpose, because it is the same question asked
// the same way: a modal at the moment somebody opens, views or copies something
// that needs it, an answer checked while the dialog is still up, and a refusal
// said in the dialog rather than after it has gone. What differs is what is
// kept: the password belongs to the open archive, in memory, and is asked for
// again after a restart. See docs/adr/0116-an-archive-password-is-held-in-memory-by-the-open-archive.md.
MoleDialog {
    id: dialog
    objectName: "archivePassphraseDialog"

    /// The archive's file name, which is the whole of what the dialog has to
    /// say about which password it wants.
    property string archiveName: ""

    title: "Password for " + archiveName
    preferredWidth: 460

    footer: ConfirmButtons {
        acceptText: "Open"
        acceptEnabled: passwordField.text.length > 0
        actWithoutClosing: true
        keyboardOn: "none"
    }

    // Cleared before the enter transition, not after it: see UnlockDialog and
    // MOLE-471.
    onAboutToShow: {
        passwordError.text = ""
        passwordField.text = ""
    }
    onOpened: passwordField.forceActiveFocus()

    onApplied: App.supplyArchivePassphrase(passwordField.text)

    Connections {
        target: App
        function onArchivePassphraseAttempted(ok, error) {
            if (!dialog.visible)
                return
            if (ok) {
                passwordField.text = ""
                passwordError.text = ""
                dialog.close()
            } else {
                passwordError.text = error
                passwordField.selectAll()
                passwordField.forceActiveFocus()
            }
        }
    }

    // Backing out leaves the archive browsable as far as it goes without one;
    // whatever was waiting on the password is dropped.
    onRejected: App.abandonArchivePassphrase()

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: App.colour.textSecondary
            font.pixelSize: App.secondaryTextSize
            text: "The files in this archive are encrypted. The password is kept "
                  + "only until the archive is closed, and is never saved."
        }

        TextField {
            id: passwordField
            objectName: "archivePasswordField"
            Layout.fillWidth: true
            echoMode: TextInput.Password
            placeholderText: "Password"
            onAccepted: if (text.length > 0) dialog.applied()
        }

        Label {
            id: passwordError
            objectName: "archivePasswordError"
            Layout.fillWidth: true
            visible: text.length > 0
            color: App.colour.bad
            font.pixelSize: App.secondaryTextSize
            wrapMode: Text.WordWrap
        }
    }
}
