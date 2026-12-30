import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A ComboBox whose dropdown is as wide as the names in it.
//
// `implicitContentWidthPolicy: WidestText` sizes the *closed* control, and that
// part worked. The list it drops down is a separate measurement and the two did
// not agree. The style builds each row as an ItemDelegate in its own default font
// with padding of its own, and then hands the list the control's width -- so every
// row was asked to draw text a third larger than the control had measured, in less
// room than the control had, and elided it. "Identical contents" arrived in the
// list it is chosen from as "Identical c...", which is the one place the whole
// name matters.
//
// Two things fix it. A row is laid out the way the closed control is -- the same
// font and the same padding either side -- and the list is made as wide as its
// widest row rather than as wide as the control happens to be.
ComboBox {
    id: picker

    implicitContentWidthPolicy: ComboBox.WidestText

    // The control's own colour, which the style of Qt 6.4 paints behind it. Said here
    // because the window no longer hands a background down -- see ADR-0074 -- and
    // without it the style falls back to Material's own grey, which is a colour
    // nobody in this application chose.
    Material.background: App.colour.panel

    /// The label of entry `index`, however the model spells one: a `textRole` out
    /// of an object, or the entry itself when it is already a string.
    function labelAt(index) {
        const entry = model ? model[index] : undefined
        if (entry === undefined || entry === null)
            return ""
        if (textRole.length > 0 && entry[textRole] !== undefined)
            return String(entry[textRole])
        return String(entry)
    }

    /// What the widest label is expected to need, before any row exists to ask.
    ///
    /// An estimate, not the answer: the rows are not built until the list is opened
    /// for the first time, and a list that is the wrong width for one frame is a
    /// list that visibly jumps as it appears. What a row really asks for arrives
    /// below and wins, because the style is what decides how a row is laid out and
    /// it does not agree with a plain Text to the pixel.
    property real estimatedRowWidth: 0
    /// The widest any row has actually asked to be. Grows only, so opening the list
    /// twice cannot make it narrower than it was.
    property real measuredRowWidth: 0

    /// How far in the closed control's label starts: its own padding, and that of the
    /// field the style draws the label in.
    readonly property real labelInset: leftPadding + (contentItem ? contentItem.leftPadding : 0)

    function remeasure() {
        const entries = picker.model
        let widest = 0
        if (entries && entries.length !== undefined) {
            for (let i = 0; i < entries.length; ++i) {
                ruler.text = picker.labelAt(i)
                widest = Math.max(widest, ruler.implicitWidth)
            }
        }
        picker.estimatedRowWidth = widest
        // The rows that measured the old labels have nothing to say about the new
        // ones, so their answer goes with them.
        picker.measuredRowWidth = 0
    }

    function noteRowWidth(width) {
        if (width > picker.measuredRowWidth)
            picker.measuredRowWidth = width
    }

    /// As tall as a FormField beside it, for a form rather than a toolbar. The
    /// style's own picker is 56 px with 16 px inside, and a form row with one of
    /// those beside a 30 px field is a row the picker decides the height of. See
    /// MOLE-496 and ui/FormField.qml.
    property bool compact: false

    Binding {
        target: picker
        property: "implicitHeight"
        value: 30
        when: picker.compact
    }
    // The text sits in a field of the style's own with its own padding, so that is
    // where the room is taken back.
    Binding {
        target: picker.contentItem
        property: "topPadding"
        value: 0
        when: picker.compact
    }
    Binding {
        target: picker.contentItem
        property: "bottomPadding"
        value: 0
        when: picker.compact
    }
    Binding {
        target: picker.contentItem
        property: "leftPadding"
        value: 8
        when: picker.compact
    }

    onModelChanged: remeasure()
    onFontChanged: remeasure()
    Component.onCompleted: remeasure()

    Text {
        id: ruler
        visible: false
        font: picker.font
    }

    // The list is ours rather than the style's, laid out the way the style lays out
    // its own. Two things about the style's could not be left alone: it is as wide as
    // the control whatever is in it, and what it paints underneath is not drawn at all
    // without a GPU -- see ui/PopupGround.qml. Putting another ground in its place
    // from outside is not the same thing: the one that was replaced goes on being
    // evaluated with nothing to belong to, and says so once for every picker.
    popup: Popup {
        // Never dimmed, as it is not modal. Declared all the same, as every popup
        // here is. See ui/DimVeil.qml.
        Overlay.modal: DimVeil {}
        Overlay.modeless: DimVeil {}

        // Never narrower than the control: a dropdown thinner than the thing it
        // drops from reads as a fault of its own.
        width: Math.max(picker.width,
                        picker.estimatedRowWidth + picker.labelInset + picker.rightPadding,
                        picker.measuredRowWidth)
        height: Math.min(contentItem.implicitHeight + topPadding + bottomPadding,
                         picker.Window.height - topMargin - bottomMargin)
        topMargin: 12
        bottomMargin: 12
        horizontalPadding: 0
        verticalPadding: 8
        transformOrigin: Item.Top

        background: PopupGround {}

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: picker.delegateModel
            currentIndex: picker.highlightedIndex
            highlightMoveDuration: 0
            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }

    delegate: ItemDelegate {
        required property int index

        width: ListView.view.width
        // The control's font, not the style's default for a list row -- a row that
        // measured its text a third wider than the control did was half the fault.
        font: picker.font
        // And its padding, so a label in the list starts where the one it drops from
        // does rather than on the list's own edge. The right side is where the
        // indicator sits on the closed control, so a row is left with an empty column
        // there; that costs a few pixels of white space and buys a list that cannot
        // cut a name in half.
        leftPadding: picker.labelInset
        rightPadding: picker.rightPadding
        highlighted: picker.highlightedIndex === index
        text: picker.labelAt(index)

        // What this row would need to draw its label whole. Reported rather than
        // assumed, because implicitWidth is the style's answer and no measurement
        // taken outside a row reproduces it exactly.
        onImplicitWidthChanged: picker.noteRowWidth(implicitWidth)
        Component.onCompleted: picker.noteRowWidth(implicitWidth)
    }
}
