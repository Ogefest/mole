import QtQuick
import QtQuick.Shapes

// One icon from the bundled set, stroked in a theme colour.
//
// The set is Lucide, shipped as its own files and turned into one SVG path by
// IconSet. Stroked here rather than loaded as a picture so that the colour is a
// binding: the same icon is right in all four themes, and a disabled entry
// draws it in textFaint like its words. Nothing here draws an icon of its own.
// See ADR-0118.
//
// `name` empty, or naming nothing the set holds, leaves `available` false and
// draws nothing, so whoever holds this can show a glyph instead.
Item {
    id: icon

    property string name
    property color color: App.colour.text
    property real size: 16

    readonly property string path: name ? App.iconPath(name) : ""
    readonly property bool available: path.length > 0

    objectName: "icon"
    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    // Antialiased edges: a stroke this thin is all edge. On the icon's own box
    // rather than on the scaled shape, so the texture is drawn at the size it is
    // shown and not stretched.
    layer.enabled: available
    layer.samples: 4
    layer.smooth: true

    Shape {
        visible: icon.available
        // The set is drawn on a 24-unit grid with a 2-unit stroke; scaling the
        // whole shape keeps the stroke in proportion at any size.
        width: 24
        height: 24
        scale: icon.size / 24
        transformOrigin: Item.TopLeft

        ShapePath {
            strokeColor: icon.color
            strokeWidth: 2
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.path }
        }
    }
}
