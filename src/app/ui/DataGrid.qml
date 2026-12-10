import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A table with selectable, copyable cells, a filter and a page.
//
// Shared by every tabular viewer -- delimited text, SQLite, Parquet -- because
// none of the behaviour here is specific to where the rows came from. The
// alternative was three copies of the selection arithmetic, which is three
// places for it to drift.
//
// Every row index here is counted from the top of the page rather than the top
// of the table, which is the coordinate system the model, the cursor arithmetic
// and copyBlock() all work in. The footer is the only place a row's number
// within the whole table appears. See ADR-0045.
Item {
    id: grid

    /// A TableModel. Whatever fills it is the caller's business.
    property var table: null

    /// The height of one row, in pixels. One number, where the row-height
    /// provider and the delegate each had their own 22 and the paging keys had a
    /// 25 that was not related to either. See rowsPerPage() and MOLE-398.
    readonly property int rowPixels: 22
    /// Called with (top, left, bottom, right) when the user asks for a copy.
    /// The controller owns the clipboard; this only knows what is selected.
    signal copyRequested(int top, int left, int bottom, int right)

    // The selected block, in cell coordinates. Anchor is where the drag began,
    // cursor is where it is now, so dragging backwards works like dragging
    // forwards.
    property int anchorRow: -1
    property int anchorColumn: -1
    property int cursorRow: -1
    property int cursorColumn: -1

    readonly property int selectionTop: Math.min(anchorRow, cursorRow)
    readonly property int selectionBottom: Math.max(anchorRow, cursorRow)
    readonly property int selectionLeft: Math.min(anchorColumn, cursorColumn)
    readonly property int selectionRight: Math.max(anchorColumn, cursorColumn)
    readonly property bool hasSelection: anchorRow >= 0 && cursorRow >= 0

    function isSelected(row, column) {
        return hasSelection && row >= selectionTop && row <= selectionBottom
               && column >= selectionLeft && column <= selectionRight
    }

    function selectCell(row, column) {
        anchorRow = cursorRow = row
        anchorColumn = cursorColumn = column
    }

    function extendTo(row, column) {
        if (anchorRow < 0)
            selectCell(row, column)
        cursorRow = row
        cursorColumn = column
    }

    function clearSelection() {
        anchorRow = cursorRow = anchorColumn = cursorColumn = -1
    }

    function copySelection() {
        if (hasSelection)
            grid.copyRequested(selectionTop, selectionLeft, selectionBottom, selectionRight)
    }

    function moveCursor(rowStep, columnStep, extend) {
        if (!table || cursorRow < 0)
            return
        const row = Math.max(0, Math.min(table.rows - 1, cursorRow + rowStep))
        const column = Math.max(0, Math.min(table.columns - 1, cursorColumn + columnStep))
        if (extend)
            extendTo(row, column)
        else
            selectCell(row, column)
        view.positionViewAtCell(Qt.point(column, row), TableView.Contain)
    }

    // Grouped by the reader's locale: a row number seven digits long is not
    // readable as 1284003.
    function grouped(value) {
        return Number(value).toLocaleString(Qt.locale(), 'f', 0)
    }

    // Character width for the current font, used to turn the source's width
    // hints into pixels. Measured once rather than guessed.
    TextMetrics {
        id: metrics
        font.family: App.monospaceFont
        font.pixelSize: App.secondaryTextSize
        text: "0"
    }

    // Columns are sized to what is actually in them. The header row and the grid
    // share this rather than asking the TableView, which reports -1 for a column
    // it has not laid out yet -- and the header is built before the first pass.
    //
    // A width the reader dragged wins over the computed one, and it goes through
    // here like any other: anything that sized the cells without telling the
    // separate header row would let the two drift apart. See MOLE-453.
    function columnPixels(column) {
        const dragged = userWidths[column]
        if (dragged !== undefined)
            return dragged
        return computedPixels(column)
    }

    function computedPixels(column) {
        const hints = table ? table.columnWidths : []
        const characters = column < hints.length ? hints[column] : 12
        const padded = Math.min(Math.max(characters, 4), 60) + 2
        return Math.round(padded * metrics.advanceWidth)
    }

    /// Widths the reader has dragged columns to, by column. Held for as long as
    /// the same table is on screen -- a page, a filter or a selection keeps them --
    /// and forgotten when another table arrives. Not saved between sessions: a
    /// width belongs to a column of one table, and a store keyed on that is more
    /// machinery than this is worth.
    property var userWidths: ({})

    /// The narrowest a drag can make a column: the computed floor of four
    /// characters. There is no ceiling -- getting past the sixty-character cap is
    /// the main reason to drag at all.
    readonly property int minimumColumnPixels: Math.round((4 + 2) * metrics.advanceWidth)

    function setColumnWidth(column, pixels) {
        const widths = Object.assign({}, userWidths)
        widths[column] = Math.max(minimumColumnPixels, Math.round(pixels))
        userWidths = widths
        view.forceLayout()
    }

    /// Back to the width the contents give it, so a drag can always be undone.
    function resetColumnWidth(column) {
        const widths = Object.assign({}, userWidths)
        delete widths[column]
        userWidths = widths
        view.forceLayout()
    }

    // Another table, or no table: its columns are not these.
    onTableChanged: { userWidths = ({}); view.forceLayout() }
    Connections {
        target: grid.table ? grid.table : null
        function onSourceChanged() { grid.userWidths = ({}); view.forceLayout() }
    }

    // A selection is a set of row indices, and every reset of the model -- a new
    // source, a different table, a filter, a page -- makes those indices mean
    // something else. Held on to, a block would name rows nobody selected.
    Connections {
        target: grid.table ? grid.table : null
        function onModelReset() { grid.clearSelection() }
    }

    /// How many rows a page is, measured from the viewport the same way
    /// FilePane::entriesPerPage() does. One when the rows have no height yet,
    /// because a page of nothing moves nothing.
    function rowsPerPage() {
        // The row height the provider hands the view, and the view's own height.
        if (grid.rowPixels <= 0 || view.height <= 0)
            return 1
        return Math.max(1, Math.floor(view.height / grid.rowPixels))
    }

    Keys.onPressed: function(event) {
        if (event.matches(StandardKey.Copy)) {
            copySelection()
            event.accepted = true
            return
        }
        const extend = (event.modifiers & Qt.ShiftModifier) !== 0
        // Ctrl turns the paging keys into page moves, which is what PdfPreview,
        // TextPreview and HexPreview already do -- see ViewerKeys.qml. Plain
        // PgUp and PgDn go on moving the cursor inside the page.
        const control = (event.modifiers & Qt.ControlModifier) !== 0
        if (control && table) {
            switch (event.key) {
            case Qt.Key_PageDown: table.nextPage();     event.accepted = true; return
            case Qt.Key_PageUp:   table.previousPage(); event.accepted = true; return
            case Qt.Key_Home:     table.firstPage();    event.accepted = true; return
            case Qt.Key_End:      table.lastPage();     event.accepted = true; return
            }
        }
        switch (event.key) {
        case Qt.Key_Up:    moveCursor(-1, 0, extend); event.accepted = true; break
        case Qt.Key_Down:  moveCursor(1, 0, extend);  event.accepted = true; break
        case Qt.Key_Left:  moveCursor(0, -1, extend); event.accepted = true; break
        case Qt.Key_Right: moveCursor(0, 1, extend);  event.accepted = true; break
        // A page is what fits, not 25: the constant was a guess at a table's
        // height and meant something different at every window size -- and the
        // pane next to it measures. See rowsPerPage() below and MOLE-398.
        case Qt.Key_PageDown: moveCursor(rowsPerPage(), 0, extend); event.accepted = true; break
        case Qt.Key_PageUp:   moveCursor(-rowsPerPage(), 0, extend); event.accepted = true; break
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Headers scroll with the grid but never leave the top.
        Item {
            Layout.fillWidth: true
            implicitHeight: 26
            clip: true

            Row {
                x: -view.contentX
                height: parent.height

                Connections {
                    target: grid.table ? grid.table : null
                    function onTableChanged() { view.forceLayout() }
                }

                Repeater {
                    model: grid.table ? grid.table.columns : 0
                    delegate: Rectangle {
                        id: headerCell
                        required property int index
                        objectName: "gridHeader" + index
                        width: grid.columnPixels(index)
                        height: 26
                        color: App.colour.hover
                        border.width: 1
                        border.color: App.colour.border

                        Label {
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            verticalAlignment: Text.AlignVCenter
                            text: grid.table ? grid.table.headerAt(index) : ""
                            elide: Text.ElideRight
                            font.pixelSize: App.smallTextSize
                            font.bold: true
                            color: App.colour.textSecondary
                        }

                        // The column's right edge, to drag. Measured in the grid's
                        // coordinates rather than its own, because the handle rides
                        // on the edge it is moving. A double click forgets the drag.
                        // It is the header's, so a press here never starts a cell
                        // selection or moves the cursor. See MOLE-453.
                        MouseArea {
                            objectName: "gridResize" + headerCell.index
                            width: 8
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.right: parent.right
                            anchors.rightMargin: -4
                            z: 1
                            cursorShape: Qt.SplitHCursor
                            preventStealing: true

                            property real pressedAt: 0
                            property real widthAtPress: 0

                            onPressed: function(mouse) {
                                pressedAt = mapToItem(grid, mouse.x, 0).x
                                widthAtPress = grid.columnPixels(headerCell.index)
                            }
                            onPositionChanged: function(mouse) {
                                if (pressed)
                                    grid.setColumnWidth(headerCell.index,
                                        widthAtPress + mapToItem(grid, mouse.x, 0).x - pressedAt)
                            }
                            onDoubleClicked: grid.resetColumnWidth(headerCell.index)
                        }
                    }
                }
            }
        }

        TableView {
            id: view
            objectName: "tableGrid"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            focus: true
            model: grid.table
            boundsBehavior: Flickable.StopAtBounds

            columnWidthProvider: function(column) { return grid.columnPixels(column) }
            rowHeightProvider: function(row) { return grid.rowPixels }

            ScrollBar.vertical: ScrollBar {}
            ScrollBar.horizontal: ScrollBar {}

            // A notch is three rows, and Shift turns it into three rows' worth
            // sideways. See PreviewWheel.qml.
            PreviewWheel {
                flickable: view
                lineHeight: grid.rowPixels + view.rowSpacing
            }

            delegate: Rectangle {
                required property int row
                required property int column
                required property string cell

                implicitWidth: 100
                implicitHeight: grid.rowPixels
                color: grid.isSelected(row, column) ? App.colour.selection
                     : (row % 2 === 0 ? App.colour.pane : App.colour.panel)
                border.width: grid.cursorRow === row && grid.cursorColumn === column ? 1 : 0
                border.color: App.colour.accent

                Label {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    verticalAlignment: Text.AlignVCenter
                    text: cell
                    elide: Text.ElideRight
                    font.family: App.monospaceFont
                    font.pixelSize: App.secondaryTextSize
                    // A null reads differently from an empty string, because the
                    // difference is usually what the reader is looking for.
                    color: cell === "NULL" ? App.colour.textFaint : App.colour.textSecondary
                    font.italic: cell === "NULL"
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    onPressed: function(mouse) {
                        grid.forceActiveFocus()
                        if (mouse.modifiers & Qt.ShiftModifier)
                            grid.extendTo(row, column)
                        else
                            grid.selectCell(row, column)
                    }
                    // Dragging across the grid extends the block, the way it
                    // does in a spreadsheet.
                    onPositionChanged: function(mouse) {
                        if (pressed)
                            grid.extendTo(row, column)
                    }
                }
            }
        }

        // ---- which page of the table -----------------------------------------
        //
        // Hidden when the whole table fits on one page, so a small file looks
        // exactly as it did before there was a page at all.

        ToolBar {
            objectName: "gridPager"
            Layout.fillWidth: true
            visible: grid.table ? grid.table.pageCount > 1 : false
            Material.background: App.colour.panel

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 2

                ToolButton {
                    objectName: "gridFirstPage"
                    text: "⏮"
                    enabled: grid.table && grid.table.page > 0
                    focusPolicy: Qt.NoFocus
                    font.pixelSize: App.smallTextSize
                    onClicked: grid.table.firstPage()
                    ToolTip.text: "First page  (Ctrl+Home)"
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                }
                ToolButton {
                    objectName: "gridPreviousPage"
                    text: "◀"
                    enabled: grid.table && grid.table.page > 0
                    focusPolicy: Qt.NoFocus
                    font.pixelSize: App.smallTextSize
                    onClicked: grid.table.previousPage()
                    ToolTip.text: "Previous page  (Ctrl+PgUp)"
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                }
                ToolButton {
                    objectName: "gridNextPage"
                    text: "▶"
                    enabled: grid.table && grid.table.page < grid.table.pageCount - 1
                    focusPolicy: Qt.NoFocus
                    font.pixelSize: App.smallTextSize
                    onClicked: grid.table.nextPage()
                    ToolTip.text: "Next page  (Ctrl+PgDn)"
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                }
                ToolButton {
                    objectName: "gridLastPage"
                    text: "⏭"
                    enabled: grid.table && grid.table.page < grid.table.pageCount - 1
                    focusPolicy: Qt.NoFocus
                    font.pixelSize: App.smallTextSize
                    onClicked: grid.table.lastPage()
                    ToolTip.text: "Last page  (Ctrl+End)"
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                }

                Label {
                    objectName: "gridPageNumber"
                    Layout.leftMargin: 6
                    text: grid.table ? "Page " + (grid.table.page + 1) + " of " + grid.table.pageCount : ""
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                }

                Item { Layout.fillWidth: true }

                // The one place a row's number within the whole table is said.
                // The total can arrive after the first frame -- counting a
                // database table happens off this thread -- so the range reads
                // on its own and the total is added when it turns up.
                Label {
                    objectName: "gridPageRange"
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                    elide: Text.ElideRight
                    text: {
                        if (!grid.table || grid.table.rows <= 0)
                            return ""
                        const first = grid.table.firstRowOnPage + 1
                        const last = grid.table.firstRowOnPage + grid.table.rows
                        const range = "rows " + grid.grouped(first) + "–" + grid.grouped(last)
                        return grid.table.matchingRows < 0
                             ? range
                             : range + " of " + grid.grouped(grid.table.matchingRows)
                    }
                }
            }
        }

        // ---- what is selected ------------------------------------------------

        ToolBar {
            Layout.fillWidth: true
            visible: grid.hasSelection
            Material.background: App.colour.panel

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8

                Label {
                    Layout.fillWidth: true
                    color: App.colour.textMuted
                    font.pixelSize: App.smallTextSize
                    elide: Text.ElideRight
                    text: {
                        if (!grid.hasSelection || !grid.table)
                            return ""
                        const cells = (grid.selectionBottom - grid.selectionTop + 1)
                                    * (grid.selectionRight - grid.selectionLeft + 1)
                        if (cells === 1)
                            return grid.table.headerAt(grid.selectionLeft) + ":  "
                                   + grid.table.cellAt(grid.selectionTop, grid.selectionLeft)
                        return cells + " cells selected  ·  Ctrl+C to copy"
                    }
                }
            }
        }
    }
}
