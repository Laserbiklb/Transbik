import QtQuick
import QtQuick.Shapes
import Transbik

// Пунктирная рамка — место, куда перетаскивают папку. active — над ней держат папку.
Item {
    id: root
    property real radius: Theme.radiusLg
    property real lineWidth: 1.5
    property bool active: false
    Rectangle { anchors.fill: parent; radius: root.radius; color: root.active ? "#1f4d94ff" : "transparent" }
    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.active ? Theme.acc : Theme.line
            strokeWidth: root.lineWidth
            strokeStyle: ShapePath.DashLine
            dashPattern: [4, 3]
            fillColor: "transparent"
            PathRectangle {
                x: root.lineWidth / 2; y: root.lineWidth / 2
                width: root.width - root.lineWidth; height: root.height - root.lineWidth
                radius: root.radius
            }
        }
    }
}
