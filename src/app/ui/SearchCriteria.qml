import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Every criterion a search can carry, asked once and hosted twice.
//
// This was thirty-five fields inside LiveSearchView.qml until MOLE-168. A chain's
// filter step asks the same questions of the same controller -- narrowing a list is
// the commonest thing anybody does between two operations -- and the alternative to
// one component was two copies of this grid, which would have disagreed inside a
// week: a criterion added to one and not the other is a search that can express
// something a chain cannot, or the reverse, and nothing would have said so.
//
// **A component and not a generated form.** The other candidates were building this
// from StepParameter declarations, and opening the search tab in a configuring mode.
// The first turns thirty-five deliberate layout decisions into a table nobody can
// tune; the second makes a tab a dialog and gives the chain editor a tab's keyboard.
// See the epic's note on the interface question, which is where this resolved.
//
// **The host owns the width.** Inside the search view it is a ScrollView's
// availableWidth; a chain editor will have its own answer. Nothing else here reaches
// outside itself, which is what made the extraction a move rather than a rewrite.
//
// `objectName` is unchanged on every field, so every test that drove the search
// view before this drives it still -- which is the assertion that this changed
// nothing about the search.
GridLayout {
    id: criteria
    objectName: "advancedCriteria"

    /// The LiveSearchController whose criteria these are. Every field below reads
    /// and writes it, and it is the only thing this component knows about.
    required property var controller

    /// Whether the host narrows the answer by kind, date and size once it is
    /// here -- the search view does, with chips over its results -- so this form
    /// need not ask them first. They stay on the line (`type:`, `modified:`,
    /// `size:`) for narrowing before a search, and in this form for a host with
    /// no answer to narrow, such as a chain's filter step. See MOLE-494.
    property bool answerHasFacets: false

    columns: 6
    // Wider than the fields are padded: the room is between the boxes, not inside
    // them. The check boxes here drop the style's 15 px above and below for the
    // same reason -- one of them made its row half again as tall as the rest.
    // See MOLE-496.
    columnSpacing: 14
    rowSpacing: 10

    // Where to search is a field, not a tab. Searching everything ever
    // scanned used to be a separate window with its own form and its own
    // idea of what a search was; it is a scope, and the difference
    // between the two was only ever which engine could answer.
    //
    // Here rather than in front of More since ADR-0067: the basic view
    // says where the search is aimed and this is where it is chosen.
    // `everywhere:yes` on the line does the same thing.
    Label { text: "Search in"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    Picker {
        compact: true
        objectName: "searchScope"
        Layout.columnSpan: 2
        Layout.preferredWidth: 200
        model: ["This folder", "Everywhere indexed"]
        currentIndex: controller && controller.everywhere ? 1 : 0
        font.pixelSize: App.secondaryTextSize
        onActivated: if (controller) controller.everywhere = (currentIndex === 1)
    }
    FormField {
        objectName: "searchRootField"
        Layout.fillWidth: true
        Layout.columnSpan: 2
        visible: !(controller && controller.everywhere)
        text: controller ? controller.rootUri : ""
        selectByMouse: true
        font.pixelSize: App.secondaryTextSize
        onEditingFinished: if (controller) controller.rootUri = text
    }
    // Beside the folder it limits, since MOLE-498: it was at the end of a row
    // called Shape, with four switches that had nothing to do with it. Gone with
    // the folder when the scope is everywhere indexed, which has no folder.
    CheckBox {
        objectName: "thisFolderOnlyToggle"
        verticalPadding: 4
        visible: !(controller && controller.everywhere)
        text: "this folder only"
        font.pixelSize: App.secondaryTextSize
        checked: controller ? controller.maxDepth === 0 : false
        onToggled: if (controller) controller.maxDepth = checked ? 0 : -1
    }
    // In its place when the scope is everywhere: which of the scanned
    // volumes, and how much each holds. The retired tab's one control.
    // Exactly one of the two (the folder with its switch, or this) is visible,
    // which is what keeps this row at six cells however the scope is set -- a GridLayout skips an
    // invisible item, so a row that could show neither would pull the
    // next one up into it.
    Picker {
        compact: true
        objectName: "searchVolume"
        Layout.fillWidth: true
        Layout.columnSpan: 3
        visible: controller && controller.everywhere === true
        model: controller ? controller.volumeLabels : []
        currentIndex: controller ? controller.volumeIndex : 0
        font.pixelSize: App.secondaryTextSize
        onActivated: if (controller) controller.volumeIndex = currentIndex
    }

    // The name, and what to make of it. Behind More since ADR-0067: the
    // line above says all three of these and more, so the basic view has
    // one box that takes a query rather than four.
    // "Words" since MOLE-493: plain words ask a name, the words on an image and
    // what a file says about itself, and the picker beside them narrows that to
    // the name when the name is what is meant.
    Label { text: "Words"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        id: queryField
        objectName: "searchQueryField"
        Layout.fillWidth: true
        Layout.columnSpan: 4
        text: controller ? controller.queryText : ""
        selectByMouse: true
        font.pixelSize: App.secondaryTextSize
        onTextChanged: if (controller) controller.queryText = text
        onAccepted: if (controller) controller.start()
        // Down out of the box and into the results: once a search has
        // answered, the answers are where the keyboard should be.
        Keys.onDownPressed: resultList.takeFocus()
    }
    // Where the words are looked for, and how. The first two are plain words
    // and `name:`; the last two read the words as a pattern for the name. See
    // MOLE-493.
    Picker {
        compact: true
        objectName: "nameMode"
        Layout.preferredWidth: 150
        model: ["anywhere", "in names", "name matches", "name expression"]
        currentIndex: !controller ? 0
                    : controller.nameMode > 0 ? controller.nameMode + 1
                    : (controller.namesOnly ? 1 : 0)
        font.pixelSize: App.secondaryTextSize
        onActivated: {
            if (!controller)
                return
            controller.nameMode = currentIndex >= 2 ? currentIndex - 1 : 0
            controller.namesOnly = currentIndex >= 1
        }
    }

    // Inside the files, as one more place for the same words to be -- a switch
    // and not a second box. There was a "Text inside" box here, and two boxes
    // that both take words are two boxes nobody can tell apart without knowing
    // which one opens every file. `content:` on the line is still the criterion
    // every row must also meet. See MOLE-497 and ADR-0113.
    Item { Layout.preferredWidth: 1; Layout.preferredHeight: 1 }
    RowLayout {
        Layout.columnSpan: 5
        spacing: 12

        CheckBox {
            objectName: "searchInsideToggle"
            verticalPadding: 4
            text: "Also look inside the files"
            font.pixelSize: App.secondaryTextSize
            // Plain words only: a name pattern is about the name. And not
            // everywhere indexed, which is answered from the index and never
            // walked.
            enabled: controller ? controller.wordsAskEverything && !controller.everywhere : false
            checked: controller ? controller.searchInside : false
            onToggled: if (controller) controller.searchInside = checked
        }
        // With the words it changes, since MOLE-498. Whole words make the words
        // a name, which is why the switch beside it greys when this is on.
        CheckBox {
            objectName: "wholeWordToggle"
            verticalPadding: 4
            text: "whole words"
            font.pixelSize: App.secondaryTextSize
            checked: controller ? controller.wholeWord : false
            onToggled: if (controller) controller.wholeWord = checked
        }
    }

    Label {
        objectName: "contentCost"
        Layout.columnSpan: 6
        Layout.fillWidth: true
        visible: controller ? controller.readsFileContents : false
        text: "Opens every file it reaches; the other criteria narrow first."
        color: App.colour.textFaint
        font.pixelSize: App.smallTextSize
        wrapMode: Text.Wrap
    }

    Label { text: "Extension"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        objectName: "extensionField"
        Layout.columnSpan: 5
        Layout.preferredWidth: 160
        placeholderText: "jpg, jpeg, heic"
        text: controller ? controller.extension : ""
        font.pixelSize: App.secondaryTextSize
        onTextChanged: if (controller) controller.extension = text
    }


    // Always visible, greyed when the scope has nothing recorded. A
    // missing field is a capability nobody ever discovers.
    // "File details" since MOLE-498, the name the chips over the results give the
    // same thing. It was "It says", which nobody could guess.
    Label { text: "File details"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    ColumnLayout {
        objectName: "factCriteria"
        Layout.columnSpan: 5
        Layout.fillWidth: true
        spacing: 8

        Repeater {
            model: controller ? controller.factKeys : []
            delegate: RowLayout {
                required property string modelData
                spacing: 10

                Label {
                    Layout.preferredWidth: 130
                    text: modelData
                    color: App.colour.textMuted
                    font.family: App.monospaceFont
                    font.pixelSize: App.smallTextSize
                }
                FormField {
                    objectName: "factField_" + modelData
                    Layout.preferredWidth: 220
                    font.pixelSize: App.secondaryTextSize
                    text: controller ? (controller.factCriteria[modelData] || "") : ""
                    onTextEdited: {
                        if (!controller)
                            return
                        var all = Object.assign({}, controller.factCriteria)
                        all[modelData] = text
                        controller.factCriteria = all
                    }
                }
            }
        }

        Label {
            objectName: "noMetadataHere"
            Layout.fillWidth: true
            visible: controller ? !controller.metadataAvailable : true
            text: "Nothing here was indexed with file details — a scan with them on adds fields here."
            color: App.colour.textFaint
            font.pixelSize: App.smallTextSize
            wrapMode: Text.Wrap
        }
    }

    Label { visible: !criteria.answerHasFacets; text: "Is a"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    Flow {
        visible: !criteria.answerHasFacets
        objectName: "typeClasses"
        // Five, so this row fills the grid's six -- see searchQueryField above.
        Layout.columnSpan: 5
        Layout.fillWidth: true
        spacing: 6

        Repeater {
            model: controller ? controller.allTypeClasses : []
            delegate: CheckBox {
                verticalPadding: 4
                required property string modelData
                text: modelData
                font.pixelSize: App.secondaryTextSize
                checked: controller && controller.typeClasses.indexOf(modelData) >= 0
                onToggled: {
                    if (!controller)
                        return
                    var picked = controller.typeClasses.slice()
                    const at = picked.indexOf(modelData)
                    if (checked && at < 0)
                        picked.push(modelData)
                    else if (!checked && at >= 0)
                        picked.splice(at, 1)
                    controller.typeClasses = picked
                }
            }
        }
    }

    Label { visible: !criteria.answerHasFacets; text: "Changed"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        visible: !criteria.answerHasFacets
        objectName: "modifiedFromField"
        Layout.preferredWidth: 130
        placeholderText: "last 7 days"
        text: controller ? controller.modifiedFrom : ""
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.modifiedFrom = text
    }
    Label { visible: !criteria.answerHasFacets; text: "to"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        visible: !criteria.answerHasFacets
        objectName: "modifiedToField"
        Layout.preferredWidth: 130
        placeholderText: "today"
        text: controller ? controller.modifiedTo : ""
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.modifiedTo = text
    }
    Item { visible: !criteria.answerHasFacets; Layout.fillWidth: true; Layout.columnSpan: 2 }

    Label { text: "Path has"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        objectName: "pathField"
        Layout.columnSpan: 4
        Layout.fillWidth: true
        placeholderText: "invoices/2026"
        text: controller ? controller.pathText : ""
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.pathText = text
    }
    CheckBox {
        verticalPadding: 4
        objectName: "excludePathToggle"
        text: "not"
        font.pixelSize: App.secondaryTextSize
        checked: controller ? controller.excludePath : false
        onToggled: if (controller) controller.excludePath = checked
    }

    Label { text: "Skip folders"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        objectName: "excludedField"
        Layout.columnSpan: 5
        Layout.fillWidth: true
        placeholderText: "node_modules, .git, build"
        text: controller ? controller.excluded : ""
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.excluded = text
    }

    // What kind of entry to list. This row was "Shape" and held five switches
    // with nothing in common; whole words went to the words and this folder only
    // to the folder, and what is left is what is shown. See MOLE-498.
    Label { text: "Show"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    RowLayout {
        Layout.columnSpan: 5
        Layout.fillWidth: true
        spacing: 12

        Picker {
            compact: true
            objectName: "kindMode"
            Layout.preferredWidth: 150
            model: ["files and folders", "files only", "folders only"]
            currentIndex: controller ? controller.kindMode : 0
            font.pixelSize: App.secondaryTextSize
            onActivated: if (controller) controller.kindMode = currentIndex
        }
        CheckBox {
            verticalPadding: 4
            objectName: "emptyOnlyToggle"
            text: "empty only"
            font.pixelSize: App.secondaryTextSize
            checked: controller ? controller.emptyOnly : false
            onToggled: if (controller) controller.emptyOnly = checked
        }
        CheckBox {
            verticalPadding: 4
            objectName: "hiddenToggle"
            text: "hidden files"
            font.pixelSize: App.secondaryTextSize
            checked: controller ? controller.includeHidden : true
            onToggled: if (controller) controller.includeHidden = checked
        }
        Item { Layout.fillWidth: true }
    }

    Label { visible: !criteria.answerHasFacets; text: "Size from"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        visible: !criteria.answerHasFacets
        id: minSizeField
        objectName: "minSizeField"
        Layout.preferredWidth: 110
        placeholderText: "10M"
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.setSizeRange(minSizeField.text, maxSizeField.text)
    }
    Label { visible: !criteria.answerHasFacets; text: "to"; color: App.colour.textMuted; font.pixelSize: App.secondaryTextSize }
    FormField {
        visible: !criteria.answerHasFacets
        id: maxSizeField
        objectName: "maxSizeField"
        Layout.preferredWidth: 110
        placeholderText: "2G"
        font.pixelSize: App.secondaryTextSize
        onTextEdited: if (controller) controller.setSizeRange(minSizeField.text, maxSizeField.text)
    }
    Item { visible: !criteria.answerHasFacets; Layout.fillWidth: true; Layout.columnSpan: 2 }

    // The index answers instantly and might be out of date, so the toggle
    // sits with the criteria and says how old it is. See ADR-0005. It is
    // about a folder: searching everywhere indexed is the index by
    // definition, so there is nothing there to turn off.
    CheckBox {
        verticalPadding: 4
        objectName: "useIndexToggle"
        Layout.columnSpan: 2
        visible: !(controller && controller.everywhere)
        text: "Use the index"
        // Offered whenever the index answers for any of the folder, not only
        // all of it: a folder holding an indexed one is answered partly from
        // the index too. See MOLE-500.
        enabled: controller ? controller.indexTakesPart : false
        checked: controller ? controller.useIndex : true
        font.pixelSize: App.secondaryTextSize
        onToggled: if (controller) controller.useIndex = checked
    }
    Label {
        objectName: "unpushedNote"
        Layout.columnSpan: 6
        Layout.fillWidth: true
        visible: controller ? controller.unpushedNote.length > 0 : false
        text: controller ? controller.unpushedNote : ""
        color: App.colour.textFaint
        font.pixelSize: App.smallTextSize
        wrapMode: Text.Wrap
    }

    Label {
        objectName: "indexNote"
        Layout.columnSpan: controller && controller.everywhere ? 5 : 3
        Layout.fillWidth: true
        text: controller && controller.everywhere
              ? "Answered from what the last scan of each volume recorded."
              : (controller && controller.indexNote.length > 0
                    ? controller.indexNote
                    : "This folder is not indexed, so searching walks it.")
        color: App.colour.textFaint
        font.pixelSize: App.smallTextSize
        elide: Text.ElideRight
    }
}
