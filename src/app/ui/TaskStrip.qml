import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: strip

    property bool expanded: false

    readonly property bool working: App.tasks.activeCount > 0

    // Tinted while something is running. A count alone read as decoration; the
    // point of this strip is that work happening in the background should be
    // impossible to mistake for nothing happening.
    color: working ? App.colour.busy : App.colour.panel

    // An accent rule along the top, for the same reason.
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 2
        color: App.colour.accent
        visible: strip.working
    }

    // Measured, not guessed. The collapsed strip has to fit a row of buttons,
    // and a hard-coded 34px clipped them on every style whose controls are
    // taller than that.
    implicitHeight: header.implicitHeight + 12 + (expanded ? body.implicitHeight + 4 : 0)

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 4

        RowLayout {
            id: header
            Layout.fillWidth: true
            spacing: 8

            ToolButton {
                // Half-raised, which is the copy-paste-with-one-edit shape: the
                // height was App.minimumTarget and the width was left at 24.
                // See MOLE-398 and theIconOnlyControlsAreBigEnoughToHit.
                objectName: "taskStripExpander"
                text: strip.expanded ? "▾" : "▸"
                implicitWidth: App.minimumTarget
                implicitHeight: App.minimumTarget
                onClicked: strip.expanded = !strip.expanded
            }

            BusyIndicator {
                visible: strip.working
                running: visible
                implicitWidth: 18
                implicitHeight: 18
            }

            Label {
                text: {
                    if (App.tasks.count === 0)
                        return "No background work"
                    if (!strip.working)
                        return App.tasks.count + " finished"
                    return App.tasks.activeCount === 1
                           ? "1 running" : App.tasks.activeCount + " running"
                }
                color: strip.working ? App.colour.text : App.colour.textMuted
                font.pixelSize: 12
                font.bold: strip.working
            }

            // What is happening, not just how many things are. Collapsed, this
            // is the only thing on screen that says so.
            // It takes whatever room the figures beside it leave.
            WholeOnHover {
                id: activeTitle
                objectName: "activeTaskTitle"
                visible: strip.working && !strip.expanded
                Layout.fillWidth: true
                text: App.tasks.activeTitle
                color: App.colour.textSecondary
                elide: Text.ElideMiddle
                font.pixelSize: 12
            }

            ProgressBar {
                objectName: "activeTaskProgress"
                visible: strip.working && !strip.expanded
                Layout.preferredWidth: 140
                indeterminate: App.tasks.activeProgress < 0
                from: 0
                to: 100
                value: Math.max(0, App.tasks.activeProgress)
            }

            Label {
                visible: strip.working && !strip.expanded
                // As wide as it is, and the first to give way to a long title --
                // down to enough of it to read.
                Layout.fillWidth: true
                Layout.minimumWidth: Math.min(Math.ceil(implicitWidth), 120)
                Layout.maximumWidth: Math.ceil(implicitWidth)
                text: App.tasks.activeStatus
                color: App.colour.textMuted
                elide: Text.ElideRight
                font.pixelSize: 11
            }

            // How fast and how long. A copy of a large file is otherwise a bar
            // with no way to tell whether it is moving or merely present.
            Label {
                objectName: "activeTaskRate"
                visible: strip.working && App.tasks.activeRateText.length > 0
                text: App.tasks.activeRateText
                color: App.colour.link
                font.pixelSize: 11
                font.family: App.monospaceFont
            }

            Label {
                objectName: "activeTaskElapsed"
                visible: strip.working && App.tasks.activeElapsedText.length > 0
                text: App.tasks.activeElapsedText
                color: App.colour.textMuted
                font.pixelSize: 11
                font.family: App.monospaceFont
            }

            // And how much longer. Empty until the rate has settled and empty
            // again once there is nothing left, so the column comes and goes
            // rather than showing a figure nobody can act on.
            Label {
                objectName: "activeTaskTimeLeft"
                visible: strip.working && App.tasks.activeTimeLeftText.length > 0
                text: "· " + App.tasks.activeTimeLeftText + " left"
                color: App.colour.textMuted
                font.pixelSize: 11
                font.family: App.monospaceFont
            }

            // The room the title takes while there is one to show.
            Item {
                Layout.fillWidth: true
                visible: !activeTitle.visible
            }
        }

        // --- open: one list, and a tab for each half of it ------------------

        Rectangle {
            id: body
            objectName: "taskStripBody"
            visible: strip.expanded
            Layout.fillWidth: true
            implicitHeight: bodyColumn.implicitHeight + 2 * bodyColumn.anchors.margins
            // A ground of its own rather than the strip's. The strip is tinted
            // while something runs, and on that tint `hover` is within a shade of
            // nothing in every theme -- a state drawn and not seen.
            color: App.colour.panel
            radius: 4

            ColumnLayout {
                id: bodyColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    // Held, so the list does not move when the button at the end
                    // of this row comes and goes.
                    Layout.preferredHeight: App.minimumTarget
                    spacing: 2

                    StripTab {
                        objectName: "runningTab"
                        text: "Running " + App.tasks.running.count
                        current: !strip.showingFinished
                        onClicked: strip.showingFinished = false
                    }

                    StripTab {
                        objectName: "finishedTab"
                        text: "Finished " + App.tasks.finished.count
                        current: strip.showingFinished
                        failures: App.tasks.unseenFailures
                        onClicked: {
                            strip.showingFinished = true
                            App.tasks.markFailuresSeen()
                        }
                    }

                    Item { Layout.fillWidth: true }

                    StripButton {
                        objectName: "cancelAllTasks"
                        visible: !strip.showingFinished && App.tasks.running.count > 0
                        text: "Cancel all"
                        onClicked: App.tasks.cancelAll()
                    }

                    StripButton {
                        objectName: "clearFinishedTasks"
                        visible: strip.showingFinished && App.tasks.finished.count > 0
                        text: "Clear finished"
                        onClicked: App.tasks.clearFinished()
                        ToolTip.visible: hovered
                        ToolTip.text: "Finished work leaves this list by itself after an hour"
                        ToolTip.delay: 600
                    }
                }

                ListView {
                    id: list
                    objectName: "taskStripList"
                    Layout.fillWidth: true
                    // Three running tasks, which is as many as anybody has at once
                    // without meaning to, and all of them without scrolling.
                    Layout.preferredHeight: 3 * strip.runningRowHeight + 2 * spacing
                    clip: true
                    spacing: 6
                    model: strip.showingFinished ? App.tasks.finished : App.tasks.running
                    delegate: strip.showingFinished ? finishedRow : runningRow

                    Label {
                        objectName: "taskStripEmpty"
                        anchors.centerIn: parent
                        visible: list.count === 0
                        text: strip.showingFinished ? "Nothing finished" : "Nothing running"
                        color: App.colour.textMuted
                        font.pixelSize: 12
                    }

                    ScrollWheel {}
                }
            }
        }
    }

    // --- what the open strip is made of -------------------------------------

    // Which half is in front. `Running` every time the strip is opened, because a
    // task to watch or to stop is what somebody opens it for, and changed after
    // that only by a click: a list that swaps under the pointer is how the wrong
    // button gets pressed.
    property bool showingFinished: false
    onExpandedChanged: if (expanded) showingFinished = false

    // A failure that lands while the finished ones are in front has been seen.
    Connections {
        target: App.tasks
        function onUnseenFailuresChanged() {
            if (strip.expanded && strip.showingFinished)
                App.tasks.markFailuresSeen()
        }
    }

    FontMetrics {
        id: titleLine
        font.pixelSize: App.secondaryTextSize
    }
    FontMetrics {
        id: detailLine
        font.pixelSize: App.smallTextSize
    }
    readonly property int rowPadding: 6
    readonly property int runningRowHeight:
        Math.ceil(titleLine.height) + 4 + Math.ceil(detailLine.height) + 2 * rowPadding

    // One of the two tabs. The mark is the ribbon's: an accent rule along the top
    // of the one that is in front.
    component StripTab: ToolButton {
        id: tab
        property bool current: false
        /// How many tasks have failed behind this tab since it was last opened.
        property int failures: 0
        // Stated rather than left to the platform's hint, which is off where there
        // is no desktop to ask. No keyboard: a click here leaves the listing with
        // it, as every other control outside a pane does.
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        implicitHeight: App.minimumTarget
        topInset: 0
        bottomInset: 0
        topPadding: 0
        bottomPadding: 0
        leftPadding: 10
        rightPadding: 10
        background: Rectangle {
            radius: 3
            color: tab.current ? App.colour.selection : tab.hovered ? App.colour.hover : "transparent"
            Rectangle {
                visible: tab.current
                width: parent.width
                height: 2
                color: App.colour.accent
            }
        }
        contentItem: Row {
            spacing: 6
            Label {
                height: parent.height
                verticalAlignment: Text.AlignVCenter
                text: tab.text
                color: tab.current ? App.colour.text : App.colour.textSecondary
                font.pixelSize: 12
                font.bold: tab.current
            }
            Label {
                objectName: "failureMark"
                height: parent.height
                verticalAlignment: Text.AlignVCenter
                visible: tab.failures > 0
                text: tab.failures + " failed"
                color: App.colour.bad
                font.pixelSize: 12
                font.bold: true
            }
        }
    }

    // A button that reads as one before the pointer arrives: outlined at rest, and
    // on the window's ground so that it still stands out from its row when the row
    // is lit up under it.
    component StripButton: ToolButton {
        id: button
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        implicitHeight: App.minimumTarget
        implicitWidth: Math.max(64, implicitContentWidth + leftPadding + rightPadding)
        topInset: 0
        bottomInset: 0
        topPadding: 0
        bottomPadding: 0
        leftPadding: 12
        rightPadding: 12
        background: Rectangle {
            radius: 3
            color: button.down ? App.colour.selection
                   : button.hovered ? App.colour.hover : App.colour.window
            border.width: 1
            border.color: button.hovered ? App.colour.accent : App.colour.border
        }
        contentItem: Label {
            text: button.text
            color: App.colour.text
            font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    // Text that is cut only when the room has really run out, and then says all of
    // itself to whoever points at it.
    component WholeOnHover: Label {
        id: cut
        ToolTip.visible: cutHover.hovered && truncated
        ToolTip.text: text
        ToolTip.delay: 400
        HoverHandler { id: cutHover }
    }

    component Figure: Label {
        color: App.colour.textMuted
        font.pixelSize: App.smallTextSize
        font.family: App.monospaceFont
        horizontalAlignment: Text.AlignRight
    }

    // The ground a row and everything on it stand on, lit as one under the
    // pointer: which title a button belongs to is not a thing to work out.
    component RowGround: Rectangle {
        property alias lit: rowHover.hovered
        radius: 4
        color: lit ? App.colour.hover : "transparent"
        HoverHandler { id: rowHover }
    }

    Component {
        id: runningRow

        RowGround {
            id: row
            objectName: "runningTask"
            required property string taskId
            required property string title
            required property string stateText
            required property string statusText
            required property int progress
            required property string startedAtText
            required property string elapsedText
            required property var metrics

            width: ListView.view ? ListView.view.width : 0
            height: strip.runningRowHeight

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 16

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        WholeOnHover {
                            objectName: "taskTitle"
                            Layout.fillWidth: true
                            text: row.title
                            elide: Text.ElideMiddle
                            font.pixelSize: App.secondaryTextSize
                        }
                        Figure { text: row.startedAtText }
                        Figure { text: row.elapsedText; Layout.minimumWidth: 48 }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        ProgressBar {
                            Layout.preferredWidth: 160
                            indeterminate: row.progress < 0
                            from: 0
                            to: 100
                            value: Math.max(0, row.progress)
                        }

                        WholeOnHover {
                            objectName: "taskStatus"
                            Layout.fillWidth: true
                            text: row.statusText.length > 0 ? row.statusText : row.stateText
                            color: App.colour.textMuted
                            elide: Text.ElideRight
                            font.pixelSize: App.smallTextSize
                        }

                        // Whatever the task chose to publish. The strip lays it out
                        // without knowing what any of it means, which is what lets a
                        // new kind of task report a new kind of number.
                        Row {
                            spacing: 10

                            Repeater {
                                model: row.metrics
                                delegate: Label {
                                    required property var modelData
                                    text: modelData.label + " " + modelData.text
                                    color: App.colour.textMuted
                                    font.pixelSize: App.smallTextSize
                                }
                            }
                        }
                    }
                }

                StripButton {
                    objectName: "stopTask"
                    text: "Stop"
                    onClicked: App.tasks.cancelTask(row.taskId)
                }
            }
        }
    }

    Component {
        id: finishedRow

        RowGround {
            id: ended
            objectName: "finishedTask"
            required property string title
            required property string stateText
            required property string statusText
            required property bool hasFailed
            required property string startedAtText
            required property string elapsedText

            width: ListView.view ? ListView.view.width : 0
            height: Math.ceil(titleLine.height) + strip.rowPadding

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 12

                WholeOnHover {
                    objectName: "taskTitle"
                    Layout.fillWidth: true
                    text: ended.title
                    elide: Text.ElideMiddle
                    font.pixelSize: App.secondaryTextSize
                }

                // How it ended, and for the one that ended badly, why: a reason in
                // red is what somebody runs down this list for.
                WholeOnHover {
                    objectName: "taskOutcome"
                    Layout.maximumWidth: ended.width / 2
                    text: ended.hasFailed && ended.statusText.length > 0
                          ? ended.stateText + " — " + ended.statusText : ended.stateText
                    color: ended.hasFailed ? App.colour.bad : App.colour.textMuted
                    elide: Text.ElideRight
                    font.pixelSize: 12
                }
                Figure { text: ended.elapsedText; Layout.minimumWidth: 56 }
                Figure { text: ended.startedAtText; Layout.minimumWidth: 62 }
            }
        }
    }
}
