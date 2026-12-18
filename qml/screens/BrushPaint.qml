import QtQuick
import QtQuick.Shapes
import Transbik

// Кисть шага «Результат» поверх страницы: курсор — круг размера кисти, мазок — полупрозрачной линией,
// пока программа его не посчитала (с умной заливкой — несколько секунд). Отпущена кнопка — мазок уходит в главу.
// «По объекту» — вместо мазка рамка: пока нейросеть ищет контур, рамка видна пунктиром, под ней «Нейросеть ищет контур…».
// Щелчок мимо страницы — убрать кисть (сигнал leave). Средняя кнопка по-прежнему двигает страницу.
// Лежит внутри PageView: координаты — точки элемента; page — вид страницы (originX, originY, scale).
Item {
    id: root
    required property Item page
    property string brush: ""           // orig | erase
    property real size: 24              // диаметр, точки страницы
    property bool byObject: false       // «По объекту»: обвести рамкой — нейросеть найдёт контур
    signal leave()
    signal failed(string text)
    anchors.fill: parent
    visible: brush !== ""

    // мазки, которые ещё считаются: [{ pts: [[x, y], …], r }]
    property var pending: []
    property var current: []
    property var drag: null             // «По объекту»: тянется рамка [x0, y0, x1, y1] в точках страницы
    property var objPending: null       // рамка, по которой ищется контур или считается мазок
    Connections {
        target: Chapter
        function onBrushDone() { root.pending = []; if (!Chapter.samWorking) root.objPending = null }
        function onPageChanged() { root.pending = []; root.current = []; root.drag = null; root.objPending = null }
        function onBrushObjectDone(error) { if (error.length > 0) { root.objPending = null; root.failed(error) } }
    }
    function clampPage(p) { return [Math.max(0, Math.min(page.pageSize.width, p[0])), Math.max(0, Math.min(page.pageSize.height, p[1]))] }
    // рамка на экране: [x, y, w, h] в точках элемента
    function screenBox(b) {
        if (!b) return [0, 0, 0, 0]
        const x0 = Math.min(b[0], b[2]), y0 = Math.min(b[1], b[3])
        return [page.originX + x0 * page.scale, page.originY + y0 * page.scale, Math.abs(b[2] - b[0]) * page.scale, Math.abs(b[3] - b[1]) * page.scale]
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

    // «По объекту»: рамка, которую тянут, и рамка, по которой нейросеть ищет контур
    Rectangle {
        id: objRect
        readonly property var b: root.screenBox(root.drag ? root.drag : root.objPending)
        visible: root.drag !== null || root.objPending !== null
        x: b[0]; y: b[1]; width: b[2]; height: b[3]
        color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.08)
        DashedRect { anchors.fill: parent; lineWidth: 1.5; dash: [4, 3]; color: Theme.acc }
    }
    Rectangle {
        visible: Chapter.samWorking && root.objPending !== null
        x: objRect.x; y: objRect.y + objRect.height + 5
        width: samRow.implicitWidth + 20; height: 28; radius: 8
        color: Theme.raised
        Row {
            id: samRow
            x: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Spinner { anchors.verticalCenter: parent.verticalCenter; size: 12 }
            TText { anchors.verticalCenter: parent.verticalCenter; text: "Нейросеть ищет контур…"; size: 12 }
        }
    }

    // курсор: круг размера кисти (белый с тёмной каймой — виден на любом рисунке)
    Rectangle {
        visible: !root.byObject && area.containsMouse && root.onPageAt(area.mouseX, area.mouseY)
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
        cursorShape: !(containsMouse && root.onPageAt(mouseX, mouseY)) ? Qt.ArrowCursor : root.byObject ? Qt.CrossCursor : Qt.BlankCursor
        onPressed: (m) => {
            if (!root.onPageAt(m.x, m.y)) { root.leave(); return }
            if (root.byObject) {
                if (Chapter.samWorking) { root.failed("Подожди, нейросеть ещё ищет контур"); return }
                const p = root.toPage(m.x, m.y)
                root.drag = [p[0], p[1], p[0], p[1]]
                return
            }
            root.current = [root.toPage(m.x, m.y)]
        }
        onPositionChanged: (m) => {
            if (pressed && root.drag !== null) {
                const p = root.clampPage(root.toPage(m.x, m.y))
                root.drag = [root.drag[0], root.drag[1], p[0], p[1]]
                return
            }
            if (!pressed || root.current.length === 0)
                return
            const p = root.toPage(m.x, m.y), last = root.current[root.current.length - 1]
            // точки — не чаще четверти радиуса (мазок ровный, а список короткий)
            if (Math.hypot(p[0] - last[0], p[1] - last[1]) >= Math.max(1, root.size / 8))
                root.current = root.current.concat([p])
        }
        onReleased: {
            if (root.drag !== null) {
                const d = root.drag
                root.drag = null
                const x0 = Math.min(d[0], d[2]), y0 = Math.min(d[1], d[3])
                const err = Chapter.brushObject(root.brush, x0, y0, Math.abs(d[2] - d[0]), Math.abs(d[3] - d[1]))
                if (err === "small") root.failed("Обведи объект рамкой: зажми кнопку мыши и растяни")
                else if (err === "sam") root.failed("Скачиваю модель «По объекту» (~" + Models.samMb + " МБ) — когда скачается, обведи ещё раз")
                else if (err.length > 0) root.failed(err)
                else root.objPending = d
                return
            }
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
