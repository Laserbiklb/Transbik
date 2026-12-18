import QtQuick
import QtQuick.Shapes
import Transbik

// Кисть шага «Результат» поверх страницы: курсор — круг размера кисти, мазок — полупрозрачной линией,
// пока программа его не посчитала (с умной заливкой — несколько секунд). Отпущена кнопка — мазок уходит в главу.
// Щелчок мимо страницы — убрать кисть (сигнал leave). Средняя кнопка по-прежнему двигает страницу.
// Лежит внутри PageView: координаты — точки элемента; page — вид страницы (originX, originY, scale).
Item {
    id: root
    required property Item page
    property string brush: ""           // orig | erase
    property real size: 24              // диаметр, точки страницы
    signal leave()
    signal failed(string text)
    anchors.fill: parent
    visible: brush !== ""

    // мазки, которые ещё считаются: [{ pts: [[x, y], …], r }]
    property var pending: []
    property var current: []
    Connections {
        target: Chapter
        function onBrushDone() { root.pending = [] }
        function onPageChanged() { root.pending = []; root.current = [] }
    }

    function toPage(x, y) { return [(x - page.originX) / page.scale, (y - page.originY) / page.scale] }
    function onPageAt(x, y) {
        const p = toPage(x, y)
        return p[0] >= 0 && p[1] >= 0 && p[0] < page.pageSize.width && p[1] < page.pageSize.height
    }
    function polyline(pts) {
        const out = []
        for (let i = 0; i < pts.length; ++i)
            out.push(Qt.point(page.originX + pts[i][0] * page.scale, page.originY + pts[i][1] * page.scale))
        if (out.length === 1)            // точка — короткая черта, чтобы круглые концы нарисовали кружок
            out.push(Qt.point(out[0].x + 0.01, out[0].y))
        return out
    }

    Repeater {
        model: root.pending.concat(root.current.length > 0 ? [{ pts: root.current, r: root.size / 2 }] : [])
        Shape {
            required property var modelData
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.45)
                strokeWidth: Math.max(1, modelData.r * 2 * root.page.scale)
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                PathPolyline { path: root.polyline(modelData.pts) }
            }
        }
    }

    // курсор: круг размера кисти (белый с тёмной каймой — виден на любом рисунке)
    Rectangle {
        visible: area.containsMouse && root.onPageAt(area.mouseX, area.mouseY)
        readonly property real d: Math.max(4, root.size * root.page.scale)
        x: area.mouseX - d / 2; y: area.mouseY - d / 2
        width: d; height: d; radius: d / 2
        color: "transparent"
        border.width: 1; border.color: "#ffffff"
        Rectangle { anchors.fill: parent; anchors.margins: -1; radius: width / 2; color: "transparent"; border.width: 1; border.color: "#99000000" }
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: containsMouse && root.onPageAt(mouseX, mouseY) ? Qt.BlankCursor : Qt.ArrowCursor
        onPressed: (m) => {
            if (!root.onPageAt(m.x, m.y)) { root.leave(); return }
            root.current = [root.toPage(m.x, m.y)]
        }
        onPositionChanged: (m) => {
            if (!pressed || root.current.length === 0)
                return
            const p = root.toPage(m.x, m.y), last = root.current[root.current.length - 1]
            // точки — не чаще четверти радиуса (мазок ровный, а список короткий)
            if (Math.hypot(p[0] - last[0], p[1] - last[1]) >= Math.max(1, root.size / 8))
                root.current = root.current.concat([p])
        }
        onReleased: {
            if (root.current.length === 0)
                return
            const pts = root.current, r = root.size / 2
            root.current = []
            const err = Chapter.brushStroke(root.brush, r, pts)
            if (err.length > 0) { root.failed(err); return }
            root.pending = root.pending.concat([{ pts: pts, r: r }])
        }
    }
}
