import QtQuick
import QtQuick.Shapes

// Волнистое подчёркивание ошибки: шаг 7 точек, размах 3 точки, линия 1 точка — как wavy underline в макете.
Shape {
    id: w
    property color color: Theme.err
    height: 4
    preferredRendererType: Shape.CurveRenderer
    ShapePath {
        strokeColor: w.color
        strokeWidth: 1
        fillColor: "transparent"
        capStyle: ShapePath.FlatCap
        PathPolyline {
            path: {
                const pts = []
                for (let x = 0; x <= w.width; x += 0.5)
                    pts.push(Qt.point(x, 2 + 1.5 * Math.cos(2 * Math.PI * x / 7)))
                return pts
            }
        }
    }
}
