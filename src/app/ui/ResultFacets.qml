import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What an answer can be narrowed by, once it is here: chips with counts above
// the rows, each switching part of the answer off and on without asking again.
// The name filter is beside the actions above them. Counted over every row, so a chip's number
// does not move when another chip is pressed. See MOLE-493 for where a row
// matched, and MOLE-494 for kind, date and size -- which the search form used to
// ask before searching, and which are easier to answer looking at the answer.
Item {
    id: facets

    property var resultsModel: null

    /// Where plain words can match, in the order the answer lists them. The bits
    /// are MatchSource in core/index/IndexDatabase.h.
    readonly property var sources: [
        { bit: 1, label: "Name" },
        { bit: 2, label: "Text in images" },
        { bit: 4, label: "File details" },
        { bit: 16, label: "Inside files" },
        { bit: 8, label: "Looks like" }
    ]
    readonly property var kindLabels: ({
        image: "Images", video: "Video", audio: "Audio", document: "Documents",
        archive: "Archives", code: "Code", folder: "Folders", other: "Other"
    })
    readonly property var dates: [
        { days: 1, label: "Today" },
        { days: 7, label: "7 days" },
        { days: 30, label: "30 days" },
        { days: 365, label: "This year" }
    ]
    readonly property var sizes: [
        { bytes: 1024 * 1024, label: "Over 1 MB" },
        { bytes: 100 * 1024 * 1024, label: "Over 100 MB" },
        { bytes: 1024 * 1024 * 1024, label: "Over 1 GB" }
    ]

    // Read again whenever the model says a count may have moved: the revision
    // is the dependency, and the totals are what a chip is compared with.
    readonly property int revision: resultsModel ? resultsModel.facetRevision + resultsModel.totalCount : 0
    readonly property int total: resultsModel ? resultsModel.totalCount : 0
    readonly property var sourceCounts: { revision; return resultsModel ? sources.map(s => resultsModel.sourceCount(s.bit)) : [] }
    readonly property var kinds: { revision; return resultsModel ? resultsModel.kindsPresent() : [] }
    readonly property var dateCounts: { revision; return resultsModel ? dates.map(d => resultsModel.modifiedCount(d.days)) : [] }
    readonly property var sizeCounts: { revision; return resultsModel ? sizes.map(z => resultsModel.sizeCount(z.bytes)) : [] }

    /// Whether a chip would change anything: it keeps some rows and not all of
    /// them. A chip in use is always shown, so it can be switched off again.
    function useful(count, active) {
        return active || (count > 0 && count < total)
    }

    /// Whether any chip would do something, or one is doing something now. A
    /// strip with nothing to offer is no strip.
    readonly property bool offersAnything: {
        if (!resultsModel || total === 0)
            return false
        if (resultsModel.hiddenSources !== 0 || resultsModel.shownKinds.length > 0
                || resultsModel.modifiedWithinDays > 0 || resultsModel.minSizeShown > 0)
            return true
        return sourceCounts.some(n => useful(n, false)) || kinds.length > 1
            || dateCounts.some(n => useful(n, false)) || sizeCounts.some(n => useful(n, false))
    }

    visible: offersAnything
    implicitHeight: visible ? strip.implicitHeight + 10 : 0

    Flow {
        id: strip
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
                visible: facets.useful(facets.sourceCounts[index] || 0, !checked)
                text: modelData.label
                count: facets.sourceCounts[index] || 0
                checked: facets.resultsModel ? (facets.resultsModel.hiddenSources & modelData.bit) === 0 : true
                onClicked: facets.resultsModel.hiddenSources = facets.resultsModel.hiddenSources ^ modelData.bit
            }
        }

        // Kinds are chosen rather than switched off: picking Images shows the
        // images, and picking nothing shows everything.
        Repeater {
            model: facets.kinds
            FacetChip {
                required property string modelData
                readonly property bool chosen: facets.resultsModel
                                               ? facets.resultsModel.shownKinds.indexOf(modelData) >= 0 : false
                objectName: "kindChip_" + modelData
                visible: facets.kinds.length > 1 || chosen
                text: facets.kindLabels[modelData] || modelData
                count: { facets.revision; return facets.resultsModel ? facets.resultsModel.kindCount(modelData) : 0 }
                checked: chosen
                onClicked: {
                    const shown = facets.resultsModel.shownKinds.slice()
                    const at = shown.indexOf(modelData)
                    if (at >= 0)
                        shown.splice(at, 1)
                    else
                        shown.push(modelData)
                    facets.resultsModel.shownKinds = shown
                }
            }
        }

        // One date and one size at a time: each is a floor, and two floors are
        // the higher one.
        Repeater {
            model: facets.dates
            FacetChip {
                required property var modelData
                required property int index
                readonly property bool chosen: facets.resultsModel
                                               ? facets.resultsModel.modifiedWithinDays === modelData.days : false
                objectName: "dateChip_" + modelData.days
                // A window that holds exactly what the narrower one before it
                // holds offers nothing new.
                visible: chosen || (facets.useful(facets.dateCounts[index] || 0, false)
                                    && (index === 0 || facets.dateCounts[index] !== facets.dateCounts[index - 1]))
                text: modelData.label
                count: facets.dateCounts[index] || 0
                checked: chosen
                onClicked: facets.resultsModel.modifiedWithinDays = chosen ? 0 : modelData.days
            }
        }
        Repeater {
            model: facets.sizes
            FacetChip {
                required property var modelData
                required property int index
                readonly property bool chosen: facets.resultsModel
                                               ? facets.resultsModel.minSizeShown === modelData.bytes : false
                objectName: "sizeChip_" + index
                visible: chosen || (facets.useful(facets.sizeCounts[index] || 0, false)
                                    && (index === 0 || facets.sizeCounts[index] !== facets.sizeCounts[index - 1]))
                text: modelData.label
                count: facets.sizeCounts[index] || 0
                checked: chosen
                onClicked: facets.resultsModel.minSizeShown = chosen ? 0 : modelData.bytes
            }
        }

    }
}
