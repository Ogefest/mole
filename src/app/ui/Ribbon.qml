import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Every action as a row of buttons, for anybody who would rather see what Mole
// can do laid out in front of them than open a menu.
//
// **A third view of the action registry**, beside the F4 menu and the palette,
// and built from App.buildMenu() and nothing else: a tab per section in the
// registry's order, the groups each entry names, the icon and the title it
// carries. No button is declared here by name, so a plugin's action appears on
// the ribbon without the plugin knowing a ribbon exists. See ADR-0118.
//
// Four things a menu never had to solve, and how this solves them:
//
// - Staleness. A menu asks `enabled` and `checked` as it opens; this is always
//   open, so it asks again whenever App.actionsRevision moves -- which the shell
//   bumps at most once per turn of the event loop when the tab, the pane, the
//   location, the selection, the theme or the registry changed, or an action ran.
// - Focus. No button here takes the keyboard, as the ☰ button does not: after a
//   click the listing still has it, so Copy… in a dual-pane tab copies from the
//   pane that was active.
// - Width. What does not fit goes behind one overflow button at the end, which
//   opens the rest as an ordinary menu. Nothing is clipped and nothing scrolls.
// - Height. Double-click a tab to fold the ribbon to its tab row; a tab clicked
//   while folded opens its buttons over the content until one is used.
//
// See MOLE-546.
Rectangle {
    id: ribbon
    objectName: "ribbon"

    readonly property var sections: { App.actionsRevision; return App.buildMenu() }
    property int currentSection: 0
    readonly property var current: sections.length > 0
                                   ? sections[Math.min(currentSection, sections.length - 1)] : null
    readonly property bool collapsed: App.ribbonCollapsed

    readonly property int buttonWidth: 76
    readonly property int buttonHeight: 62
    readonly property int groupPadding: 12

    color: App.colour.panel
    implicitHeight: tabRow.height + (collapsed ? 0 : bodyFrame.height)

    // The current section's entries, as its groups. A group sits where its
    // first entry does, and holds every entry that names it: the menu's order
    // interleaves them -- Add to set sorts among the archive entries -- and a
    // group drawn twice would be two groups of the same name.
    function groupsOf(section) {
        var groups = []
        var at = {}
        if (!section)
            return groups
        var actions = section.actions
        for (var i = 0; i < actions.length; ++i) {
            var action = actions[i]
            var title = action.group || ""
            if (at[title] === undefined) {
                at[title] = groups.length
                groups.push({ "title": title, "actions": [] })
            }
            groups[at[title]].actions.push(action)
        }
        return groups
    }

    // Which buttons fit in `width`, and which go behind the overflow button.
    // Every button is the same width, so this is arithmetic rather than layout.
    function arrange(section, width) {
        var groups = groupsOf(section)
        var fit = function(room) {
            var shown = []
            var rest = []
            var used = 0
            for (var g = 0; g < groups.length; ++g) {
                var kept = []
                for (var a = 0; a < groups[g].actions.length; ++a) {
                    var cost = ribbon.buttonWidth + (kept.length === 0 ? ribbon.groupPadding : 0)
                    if (rest.length === 0 && used + cost <= room) {
                        kept.push(groups[g].actions[a])
                        used += cost
                    } else {
                        rest.push(groups[g].actions[a])
                    }
                }
                if (kept.length > 0)
                    shown.push({ "title": groups[g].title, "actions": kept })
            }
            return { "groups": shown, "overflow": rest }
        }
        var all = fit(width)
        if (all.overflow.length === 0)
            return all
        // Room for the overflow button itself, and then the same again.
        return fit(width - ribbon.buttonWidth)
    }

    function run(id) {
        App.triggerAction(id)
        flyout.close()
    }

    // --- the tab row ------------------------------------------------------

    Row {
        id: tabRow
        x: 8
        height: 30
        spacing: 2

        Repeater {
            model: ribbon.sections
            delegate: ToolButton {
                required property var modelData
                required property int index
                objectName: "ribbonTab"
                height: tabRow.height
                focusPolicy: Qt.NoFocus
                checkable: false
                text: modelData.title
                font.pixelSize: App.secondaryTextSize
                palette.buttonText: index === ribbon.currentSection && (!ribbon.collapsed || flyout.opened)
                                    ? App.colour.accent : App.colour.text
                background: Rectangle {
                    color: index === ribbon.currentSection && (!ribbon.collapsed || flyout.opened)
                           ? App.colour.window : "transparent"
                    radius: 3
                }
                contentItem: Label {
                    text: parent.text
                    font: parent.font
                    color: parent.palette.buttonText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    ribbon.currentSection = index
                    if (ribbon.collapsed)
                        flyout.open()
                }
                onDoubleClicked: {
                    flyout.close()
                    App.ribbonCollapsed = !App.ribbonCollapsed
                }
            }
        }
    }

    // --- the buttons --------------------------------------------------------

    component SectionBody: Item {
        id: body
        property var section
        readonly property var arranged: ribbon.arrange(section, width - 16)

        implicitHeight: ribbon.buttonHeight + 22

        Row {
            x: 8
            height: parent.height
            spacing: 0

            Repeater {
                model: body.arranged.groups
                delegate: Item {
                    id: group
                    required property var modelData
                    required property int index
                    width: buttons.width + ribbon.groupPadding
                    height: parent.height

                    Rectangle {
                        visible: group.index > 0
                        width: 1
                        height: parent.height - 8
                        y: 4
                        color: App.colour.divider
                    }

                    Row {
                        id: buttons
                        x: ribbon.groupPadding / 2
                        y: 2
                        Repeater {
                            model: group.modelData.actions
                            delegate: ToolButton {
                                id: button
                                required property var modelData
                                objectName: "ribbonButton"
                                property string actionId: modelData.id
                                width: ribbon.buttonWidth
                                height: ribbon.buttonHeight
                                focusPolicy: Qt.NoFocus
                                enabled: modelData.enabled
                                ToolTip.visible: hovered
                                ToolTip.delay: 600
                                ToolTip.text: modelData.shortcut
                                              ? modelData.title + "  (" + modelData.shortcut + ")"
                                              : modelData.title
                                background: Rectangle {
                                    radius: 3
                                    color: button.modelData.checked ? App.colour.window
                                           : button.hovered ? App.colour.window : "transparent"
                                    border.width: button.modelData.checked ? 1 : 0
                                    border.color: App.colour.accent
                                }
                                contentItem: Column {
                                    spacing: 4
                                    topPadding: 4
                                    Icon {
                                        id: buttonIcon
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        name: button.modelData.icon || ""
                                        size: 20
                                        color: button.enabled ? App.colour.accent : App.colour.textFaint
                                    }
                                    Label {
                                        visible: !buttonIcon.available
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        height: 20
                                        text: button.modelData.iconText || ""
                                        color: button.enabled ? App.colour.accent : App.colour.textFaint
                                    }
                                    Label {
                                        width: ribbon.buttonWidth - 6
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        horizontalAlignment: Text.AlignHCenter
                                        text: button.modelData.title
                                        wrapMode: Text.WordWrap
                                        maximumLineCount: 2
                                        elide: Text.ElideRight
                                        font.pixelSize: App.secondaryTextSize - 1
                                        color: button.enabled ? App.colour.text : App.colour.textFaint
                                    }
                                }
                                onClicked: ribbon.run(modelData.id)
                            }
                        }
                    }

                    Label {
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 3
                        anchors.horizontalCenter: buttons.horizontalCenter
                        text: group.modelData.title
                        font.pixelSize: App.secondaryTextSize - 2
                        color: App.colour.textMuted
                    }
                }
            }
        }

        ToolButton {
            objectName: "ribbonOverflow"
            visible: body.arranged.overflow.length > 0
            anchors.right: parent.right
            anchors.rightMargin: 8
            width: ribbon.buttonWidth
            height: ribbon.buttonHeight
            y: 2
            focusPolicy: Qt.NoFocus
            ToolTip.visible: hovered
            ToolTip.text: "More"
            contentItem: Item {
                Icon {
                    anchors.centerIn: parent
                    name: "ellipsis"
                    size: 20
                    color: App.colour.accent
                }
            }
            onClicked: overflowMenu.popup()

            Menu {
                id: overflowMenu
                objectName: "ribbonOverflowMenu"
                Overlay.modal: DimVeil {}
                Overlay.modeless: DimVeil {}
                Instantiator {
                    model: body.arranged.overflow
                    delegate: MenuItem {
                        required property var modelData
                        text: modelData.title
                        enabled: modelData.enabled
                        checkable: modelData.checkable
                        checked: modelData.checked
                        onTriggered: ribbon.run(modelData.id)
                    }
                    onObjectAdded: function(index, object) { overflowMenu.insertItem(index, object) }
                    onObjectRemoved: function(index, object) { overflowMenu.removeItem(object) }
                }
            }
        }
    }

    Rectangle {
        id: bodyFrame
        anchors.top: tabRow.bottom
        width: parent.width
        height: ribbon.collapsed ? 0 : inlineBody.implicitHeight
        visible: !ribbon.collapsed
        color: App.colour.window

        SectionBody {
            id: inlineBody
            objectName: "ribbonBody"
            anchors.fill: parent
            section: ribbon.current
        }
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: App.colour.divider
    }

    // Folded: a tab clicked opens its buttons over the content, and using one
    // folds them away again.
    Popup {
        id: flyout
        objectName: "ribbonFlyout"
        // Not modal and not dimmed: it is the ribbon, opened over the content,
        // not a question. Declared all the same, as every popup here is.
        Overlay.modal: DimVeil {}
        Overlay.modeless: DimVeil {}
        y: tabRow.height
        width: ribbon.width
        padding: 0
        focus: false
        modal: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        background: Rectangle {
            color: App.colour.window
            border.color: App.colour.divider
        }
        contentItem: SectionBody {
            implicitWidth: ribbon.width
            section: ribbon.current
        }
    }
}
