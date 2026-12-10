import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What an answer can be narrowed by, once it is here: chips with counts above
// the rows, each switching a part of the answer off and on without asking
// again. See MOLE-493 for where a row matched, and MOLE-494 for the rest.
Item {
    id: facets

    property var resultsModel: null

    /// Where plain words can match, in the order the answer lists them. The bits
    /// are MatchSource in core/index/IndexDatabase.h.
    readonly property var sources: [
        { bit: 1, label: "Name" },
        { bit: 2, label: "Text in images" },
        { bit: 4, label: "File details" },
        { bit: 8, label: "Looks like" }
    ]

    /// How many rows matched in each way, read again whenever the model says a
    /// count may have moved.
    readonly property var sourceCounts: {
        const model = facets.resultsModel
        if (!model)
            return []
        model.facetRevision // the dependency
        return sources.map(s => model.sourceCount(s.bit))
    }
    readonly property bool hasSources: sourceCounts.some(n => n > 0)

    visible: hasSources
    implicitHeight: visible ? row.implicitHeight + 8 : 0

    Flow {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        spacing: 6

        Repeater {
            model: facets.sources
            FacetChip {
                required property var modelData
                required property int index
                objectName: "sourceChip" + modelData.bit
                visible: facets.sourceCounts[index] > 0
                text: modelData.label
                count: facets.sourceCounts[index] || 0
                checked: facets.resultsModel ? (facets.resultsModel.hiddenSources & modelData.bit) === 0 : true
                onClicked: facets.resultsModel.hiddenSources = facets.resultsModel.hiddenSources ^ modelData.bit
            }
        }
    }
}
