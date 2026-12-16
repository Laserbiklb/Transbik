import QtQuick
import QtQuick.Shapes
import Transbik

// Иконка контуром из пути 24×24. Рисует видеокарта — чётко на любом масштабе экрана.
Item {
    id: root
    property string path
    property color color: Theme.dim
    property real stroke: 1.6
    property real size: 16
    property bool filled: false
    implicitWidth: size
    implicitHeight: size
    Shape {
        width: 24; height: 24
        scale: root.size / 24
        transformOrigin: Item.TopLeft
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.color
            strokeWidth: root.stroke
            fillColor: root.filled ? root.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root.path }
        }
    }
}
