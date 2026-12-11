import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Shared result list for every search flavour. Rows carry a full uri, so
// "reveal in browser" works whether the hit came from disk or from the index.
Rectangle {
    id: results

    property var resultsModel: null
    /// Whether to offer building a file set from what was found. The live search
    /// can; the index search has nowhere to put one yet.
    property bool canBuildSet: false

    signal buildSetRequested()

    /// One result's height, and so one line of the mouse wheel.
    readonly property int rowHeight: 34

    /// A new answer starts at its top, with its first row current. Called by the
    /// view when a search starts, and here whenever the answer is replaced as a
    /// whole or its first rows arrive. See MOLE-499.
    function toTop() {
        list.currentIndex = list.count > 0 ? 0 : -1
        list.positionViewAtBeginning()
    }

    /// Called by the view when the keyboard should come here.
    function takeFocus() {
        if (list.currentIndex < 0 && list.count > 0)
            list.currentIndex = 0
        list.forceActiveFocus()
    }

    /// A transcript's snippet as styled text: escaped first, so what an image
    /// said can never be markup, and then the index's private-use markers turned
    /// into marking. See IndexDatabase::kMatchOpen and MOLE-492.
    function markedSnippet(line) {
        const escaped = line.replace(/&/g, "&amp;").replace(/</g, "&lt;")
                            .replace(/>/g, "&gt;").replace(/"/g, "&quot;")
        return escaped.replace(/\uE000/g, "<b><font color=\"" + App.colour.text + "\">")
                      .replace(/\uE001/g, "</font></b>")
    }

    /// What a double-click and Enter do: what a pane does with the same row. A
    /// folder is entered, an archive is opened as one, and any other file goes
    /// to the desktop's own application for it. See MOLE-489.
    function openCurrent() {
        if (list.currentIndex < 0 || !resultsModel)
            return
        const uri = resultsModel.uriAt(list.currentIndex)
        if (uri.length === 0)
            return
        if (resultsModel.isDirAt(list.currentIndex))
            App.goTo(uri)
        else if (App.isMountableArchive(uri))
            App.openArchive(uri)
        else
            App.openExternally(uri)
    }

    /// Show in folder, and Ctrl+Enter.
    function revealCurrent() {
        if (list.currentIndex < 0 || !resultsModel)
            return
        const uri = resultsModel.uriAt(list.currentIndex)
        if (uri.length === 0)
            return
        // A folder is opened; a file has its folder opened with the cursor on it,
        // which is what "show me where this is" means.
        if (resultsModel.isDirAt(list.currentIndex))
            App.goTo(uri)
        else
            App.revealFile(uri)
    }

    /// What F3 means over a result. Named the way the window asks for it: the key
    /// is a window shortcut, so it never reaches this list, and the view above
    /// forwards it here. See MOLE-204.
    ///
    /// A folder has nothing to preview, and a key that does nothing cannot be
    /// told apart from one that is broken -- so a folder is opened, which is what
    /// Enter does and what F3 already does in a listing.
    function previewCurrentRow() {
        if (list.currentIndex < 0 || !resultsModel)
            return
        if (resultsModel.isDirAt(list.currentIndex))
            revealCurrent()
        else
            App.previewFile(resultsModel.uriAt(list.currentIndex))
    }

    color: App.colour.pane
    border.color: App.colour.border
    border.width: 1

    // What can be done with what was found. Beside the results rather than beside
    // the criteria: these act on the rows, so they belong with them.
    ToolBar {
        id: actions
        objectName: "resultActions"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 1
        // On while there is an answer, narrowed to nothing or not: the filter
        // that hid every row is here, and has to stay reachable to undo it.
        visible: results.resultsModel ? results.resultsModel.totalCount > 0 : false

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            spacing: 6

            ToolButton {
                objectName: "revealButton"
                text: "Show in folder"
                font.pixelSize: App.secondaryTextSize
                focusPolicy: Qt.NoFocus
                enabled: list.currentIndex >= 0
                ToolTip.text: "Open the folder this is in, with the cursor on it  (Ctrl+Enter)"
                ToolTip.visible: hovered
                ToolTip.delay: 600
                onClicked: results.revealCurrent()
            }
            ToolButton {
                objectName: "previewResultButton"
                text: "Preview"
                font.pixelSize: App.secondaryTextSize
                focusPolicy: Qt.NoFocus
                enabled: list.currentIndex >= 0
                ToolTip.text: "Look at this without leaving the results  (F3)"
                ToolTip.visible: hovered
                ToolTip.delay: 600
                onClicked: results.previewCurrentRow()
            }

            // Narrowing by name, where the work on these rows is: it used to be
            // a row of its own above them. See MOLE-494.
            FormField {
                objectName: "narrowResultsField"
                Layout.preferredWidth: 200
                placeholderText: "Filter names…"
                font.pixelSize: App.secondaryTextSize
                text: results.resultsModel ? results.resultsModel.filterText : ""
                // Straight onto the model that already holds the matches: no
                // walk, no query, just less of what is there.
                onTextEdited: if (results.resultsModel) results.resultsModel.filterText = text
                Keys.onEscapePressed: {
                    text = ""
                    if (results.resultsModel)
                        results.resultsModel.filterText = ""
                }
            }
            Label {
                objectName: "narrowCount"
                text: !results.resultsModel ? ""
                    : results.resultsModel.count === results.resultsModel.totalCount
                        ? App.countOf(results.resultsModel.count, "result", "results")
                        : results.resultsModel.count + " of " + results.resultsModel.totalCount
                color: App.colour.textFaint
                font.pixelSize: App.smallTextSize
            }

            Item { Layout.fillWidth: true }

            ToolButton {
                objectName: "buildSetFromResultsButton"
                visible: results.canBuildSet
                text: "Build a set"
                font.pixelSize: App.secondaryTextSize
                focusPolicy: Qt.NoFocus
                ToolTip.text: "Make a file set of these results, to keep working on them"
                ToolTip.visible: hovered
                ToolTip.delay: 600
                onClicked: results.buildSetRequested()
            }
        }
    }

    /// One clickable column title. Shows which way the rows run when it is the
    /// order in use; clicking it again turns that round. See MOLE-485.
    component ColumnHeader: AbstractButton {
        id: header
        /// What FileListModel::sortByColumn() calls this order.
        property string column
        readonly property bool active: results.resultsModel
                                       && results.resultsModel.sortColumn === column
        focusPolicy: Qt.NoFocus
        implicitHeight: 24
        hoverEnabled: true
        onClicked: results.resultsModel.sortByColumn(column)
        contentItem: Label {
            text: header.text
                  + (header.active && header.column !== "relevance"
                     ? (results.resultsModel.sortDescending ? "  \u25BC" : "  \u25B2") : "")
            horizontalAlignment: header.column === "size" ? Text.AlignRight : Text.AlignLeft
            elide: Text.ElideRight
            font.pixelSize: App.smallTextSize
            font.bold: header.active
            color: header.active ? App.colour.text
                 : (header.hovered ? App.colour.text : App.colour.textMuted)
        }
        background: Item {}
    }

    // The orders the rows can be put in. Clicked rather than chosen from a
    // menu, the way a column of a table is, and Relevance only when the search
    // ranked what it found -- `text:` and `shows:` -- since that order is the
    // search's answer and the columns are other views of it.
    ResultFacets {
        id: facetStrip
        objectName: "resultFacets"
        anchors.top: actions.visible ? actions.bottom : parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 1
        resultsModel: results.resultsModel
    }

    Rectangle {
        id: sortHeader
        objectName: "resultSortHeader"
        anchors.top: facetStrip.visible ? facetStrip.bottom : (actions.visible ? actions.bottom : parent.top)
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 1
        visible: results.resultsModel ? results.resultsModel.count > 0 : false
        height: visible ? headerRow.implicitHeight + 2 : 0
        color: "transparent"

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: App.colour.border
        }

        RowLayout {
            id: headerRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 8

            ColumnHeader {
                objectName: "sortByRelevance"
                column: "relevance"
                text: "Relevance"
                visible: results.resultsModel ? results.resultsModel.hasRanking : false
                ToolTip.text: "The order the search ranked them in, best first"
                ToolTip.visible: hovered
                ToolTip.delay: 600
            }
            ColumnHeader {
                objectName: "sortByName"
                Layout.fillWidth: true
                column: "name"
                text: "Name"
            }
            ColumnHeader {
                objectName: "sortByModified"
                Layout.preferredWidth: 130
                column: "modified"
                text: "Modified"
            }
            ColumnHeader {
                objectName: "sortBySize"
                Layout.preferredWidth: 80
                column: "size"
                text: "Size"
            }
        }
    }

    ListView {
        id: list
        objectName: "searchResults"
        anchors.top: sortHeader.visible ? sortHeader.bottom
                   : (facetStrip.visible ? facetStrip.bottom : (actions.visible ? actions.bottom : parent.top))
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 1
        clip: true
        model: results.resultsModel
        reuseItems: true
        // Walking the results should feel like walking a listing: arrows move,
        // Enter goes there, F3 looks at it without leaving.
        focus: true
        keyNavigationEnabled: true
        currentIndex: 0
        highlightMoveDuration: 0
        // Results arrive after this view exists, and a model that had no rows
        // leaves the cursor at -1. Arriving at a list of answers should put it on
        // the first one rather than nowhere.
        //
        // And the first rows of an answer are shown from the top: what the list
        // was scrolled to belonged to the last answer. Later rows a walk adds
        // leave the view where somebody has put it. See MOLE-499.
        property int countBefore: 0
        onCountChanged: {
            if (countBefore === 0 && count > 0)
                results.toTop()
            else if (currentIndex < 0 && count > 0)
                currentIndex = 0
            countBefore = count
        }
        // Replaced as a whole -- a new answer, its ranking, a sort, a chip -- is a
        // different list, so it is read from its first row.
        Connections {
            target: results.resultsModel
            function onModelReset() { results.toTop() }
        }
        ScrollBar.vertical: ScrollBar {}
        // A notch is three rows, and a wheel that reports it in pieces moves as
        // far as one that does not -- the default Flickable moved it next to
        // nothing. A line is one row. See MOLE-488.
        ScrollWheel {
            flickable: list
            lineHeight: results.rowHeight
        }

        // Enter opens, the way it does in a pane; with Ctrl it shows where the
        // result is instead. See MOLE-489.
        Keys.onReturnPressed: function(event) {
            if (event.modifiers & Qt.ControlModifier)
                results.revealCurrent()
            else
                results.openCurrent()
        }
        Keys.onEnterPressed: function(event) {
            if (event.modifiers & Qt.ControlModifier)
                results.revealCurrent()
            else
                results.openCurrent()
        }

        delegate: ItemDelegate {
            required property int index
            required property string name
            required property string uri
            required property string parentUri
            required property bool isDir
            required property string sizeText
            required property string modifiedText
            required property string iconText
            /// 0 seen now, 1 from a previous scan. See FileListModel::Provenance.
            required property int provenance
            required property string indexedAtText
            required property string matchLine
            required property int matchLineNumber
            required property string containerName
            /// MatchSource bits: how plain words found this row. See MOLE-493.
            required property int matchSources

            width: ListView.view.width
            height: results.rowHeight
            highlighted: ListView.isCurrentItem
            onClicked: list.currentIndex = index
            onDoubleClicked: {
                list.currentIndex = index
                results.openCurrent()
            }

            background: Rectangle {
                color: parent.highlighted ? App.colour.selection
                     : (hovered ? App.colour.hover : "transparent")
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 8

                Label { text: iconText; font.pixelSize: App.textSize }

                // Which archive this came out of. A row whose path is a uri
                // nobody recognises is a puzzle rather than an answer.
                Label {
                    objectName: "containerBadge"
                    visible: containerName.length > 0
                    text: "\u{1F5DC} " + containerName
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                }

                // A row a scan remembered rather than one anything has just
                // looked at. Quiet, because most rows in a mixed list are this
                // for a moment and then stop being it; and marked at all,
                // because a list that mixes the two without saying which is an
                // answer nobody can reason about. See ADR-0038.
                Label {
                    objectName: "rememberedMarker"
                    visible: provenance === 1
                    text: "\u25CB" // an open circle: seen once, not just now
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                    ToolTip.visible: hovered.hovered
                    ToolTip.text: indexedAtText !== ""
                                  ? "From the index, scanned " + indexedAtText
                                  : "From the index"
                    HoverHandler { id: hovered }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0

                    Label {
                        Layout.fillWidth: true
                        text: name
                        elide: Text.ElideMiddle
                        font.pixelSize: App.textSize
                    }
                    // Why this is a hit, when the search asked what is inside
                    // the file. A list of names would make somebody open every
                    // one of them to find out which it meant.
                    Label {
                        objectName: "matchLine"
                        Layout.fillWidth: true
                        visible: matchLine.length > 0
                        // Two kinds of line. A content: match is a line of the
                        // file, numbered and set like code. A transcript's snippet
                        // (text:) is words read off an image: no number, the body
                        // face, and the words that matched marked rather than
                        // bracketed. One line either way -- the index gives it
                        // one. See MOLE-480 and MOLE-492.
                        readonly property bool fromFile: matchLineNumber > 0
                        textFormat: fromFile ? Text.PlainText : Text.StyledText
                        text: fromFile ? matchLineNumber + ":  " + matchLine : results.markedSnippet(matchLine)
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        color: App.colour.textMuted
                        font.family: fromFile ? App.monospaceFont : Qt.application.font.family
                        font.pixelSize: App.smallTextSize
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: matchLine.length === 0
                        text: parentUri
                        elide: Text.ElideLeft
                        color: App.colour.textFaint
                        font.pixelSize: App.smallTextSize
                    }
                }

                // How plain words found this row, when it was not by its name:
                // the words on it, what it says about itself, what it holds
                // (MOLE-497), or how it looks.
                // A row found by its name needs no explaining.
                Label {
                    objectName: "matchSourceTag"
                    visible: text.length > 0
                    text: (matchSources & 1) ? ""
                        : (matchSources & 2) ? "text in image"
                        : (matchSources & 4) ? "file details"
                        : (matchSources & 16) ? "inside the file"
                        : (matchSources & 8) ? "looks like"
                        : ""
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                }

                Label {
                    objectName: "resultModified"
                    Layout.preferredWidth: 130
                    text: modifiedText
                    color: App.colour.textMuted
                    font.pixelSize: App.secondaryTextSize
                }

                Label {
                    Layout.preferredWidth: 80
                    horizontalAlignment: Text.AlignRight
                    text: sizeText
                    color: App.colour.textMuted
                    font.pixelSize: App.secondaryTextSize
                }
            }
        }
    }

    Label {
        anchors.centerIn: parent
        visible: !results.resultsModel || results.resultsModel.count === 0
        text: "No results yet"
        color: App.colour.textFaint
    }
}
