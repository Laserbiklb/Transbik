import QtQuick
import QtQuick.Shapes
import QtQuick.Controls.Basic
import Transbik

// Рамки фраз поверх страницы: синяя рамка и плашка с номером над левым верхним углом.
// Выбранная — ярче и толще, с ручками по углам. Щелчок по рамке выбирает фразу.
// Рамку можно тащить и тянуть за углы (текст в ней перечитается), правая кнопка — меню «Удалить фразу».
// adding — режим «Добавить фразу»: обвести текст мышью.
// Лежит внутри PageView: координаты — точки элемента (точки экрана); k — точек экрана в одной точке окна,
// чтобы толщина линий и размер плашек были как в макете при любом масштабе Windows.
Item {
    id: root
    required property Item page          // PageView
    property real k: 1
    property bool adding: false
    readonly property bool editable: !Chapter.busy
    readonly property bool dragging: drag.active || draw.active
    signal message(string text)          // подсказка внизу окна (рамка мала, нет моделей)
    signal addDone()                     // новая рамка нарисована (или отказ) — режим добавления выключить
    anchors.fill: parent

    // перевод точек экрана в точки картинки и обратно
    function toPageX(sx) { return (sx - page.originX) / page.scale }
    function toPageY(sy) { return (sy - page.originY) / page.scale }
    readonly property int pageW: Chapter.pageSize.width
    readonly property int pageH: Chapter.pageSize.height

    // Перетаскивание и растягивание: пока тянешь — рамка своя, на странице; отпустил — в главу (и перечитать)
    QtObject {
        id: drag
        property bool active: false
        property int n: 0
        property string mode: ""         // move | 0 | 1 | 2 | 3 (угол: левый верхний, правый верхний, левый нижний, правый нижний)
        property real sx: 0; property real sy: 0       // где нажали (экран)
        property real ox: 0; property real oy: 0; property real ow: 0; property real oh: 0   // рамка до начала (точки картинки)
        property real x: 0; property real y: 0; property real w: 0; property real h: 0       // рамка сейчас
        property bool moved: false
    }
    function beginDrag(n, mode, bx, by, bw, bh, p) {
        drag.n = n; drag.mode = mode; drag.sx = p.x; drag.sy = p.y
        drag.ox = bx; drag.oy = by; drag.ow = bw; drag.oh = bh
        drag.x = bx; drag.y = by; drag.w = bw; drag.h = bh
        drag.moved = false; drag.active = true
    }
    function moveDrag(p) {
        if (!drag.active)
            return
        const dx = (p.x - drag.sx) / page.scale, dy = (p.y - drag.sy) / page.scale
        if (!drag.moved && Math.abs(p.x - drag.sx) < 3 && Math.abs(p.y - drag.sy) < 3)
            return   // дрожь руки при щелчке — не перетаскивание
        drag.moved = true
        if (drag.mode === "move") {
            drag.x = Math.max(0, Math.min(pageW - drag.ow, Math.round(drag.ox + dx)))
            drag.y = Math.max(0, Math.min(pageH - drag.oh, Math.round(drag.oy + dy)))
            return
        }
        // угол тянется, противоположный стоит; рамка не меньше 8 × 8 и не за краем страницы
        const c = Number(drag.mode), left = c === 0 || c === 2, top = c < 2
        const fx = left ? drag.ox + drag.ow : drag.ox, fy = top ? drag.oy + drag.oh : drag.oy
        if (left) { const x = Math.max(0, Math.min(fx - 8, Math.round(drag.ox + dx))); drag.x = x; drag.w = fx - x }
        else { const r = Math.min(pageW, Math.max(fx + 8, Math.round(drag.ox + drag.ow + dx))); drag.x = fx; drag.w = r - fx }
        if (top) { const y = Math.max(0, Math.min(fy - 8, Math.round(drag.oy + dy))); drag.y = y; drag.h = fy - y }
        else { const b = Math.min(pageH, Math.max(fy + 8, Math.round(drag.oy + drag.oh + dy))); drag.y = fy; drag.h = b - fy }
    }
    function endDrag() {
        if (!drag.active)
            return
        drag.active = false
        if (drag.moved && (drag.x !== drag.ox || drag.y !== drag.oy || drag.w !== drag.ow || drag.h !== drag.oh)) {
            const err = Chapter.setPhraseBox(drag.n, drag.x, drag.y, drag.w, drag.h)
            if (err === "models") root.message("Рамка изменена, но текст в ней не перечитан: нет модели распознавания текста.")
            else if (err.length > 0) root.message(err)
        }
    }
    // Esc: перетаскивание отменяется, рамка возвращается; рисование новой рамки — тоже
    function cancel() {
        if (drag.active) { drag.active = false; return true }
        if (draw.active) { draw.active = false; return true }
        return false
    }

    Repeater {
        model: Chapter.pagePhrases
        Item {
            id: fr
            required property int n
            required property string kind
            required property int bx
            required property int by
            required property int bw
            required property int bh
            readonly property bool sel: Chapter.selected === n
            readonly property bool live: drag.active && drag.n === n
            readonly property color col: sel ? Theme.btn : Theme.acc
            x: Math.round(root.page.originX + (live ? drag.x : bx) * root.page.scale)
            y: Math.round(root.page.originY + (live ? drag.y : by) * root.page.scale)
            width: Math.max(2, Math.round((live ? drag.w : bw) * root.page.scale))
            height: Math.max(2, Math.round((live ? drag.h : bh) * root.page.scale))
            opacity: kind === "skip" ? 0.45 : 1
            z: sel ? 2 : 1
            Rectangle {
                anchors.fill: parent
                radius: 3.8 * root.k
                color: Qt.rgba(fr.col.r, fr.col.g, fr.col.b, 0.07)
                border.width: (fr.sel ? 2.5 : 1.75) * root.k
                border.color: fr.col
            }
            // номер фразы
            Rectangle {
                x: -1 * root.k
                y: -height - 1.25 * root.k
                height: 17.5 * root.k
                width: (6.25 + 6.25 * String(fr.n).length) * root.k
                radius: 3.8 * root.k
                color: fr.col
                Text {
                    anchors.centerIn: parent
                    text: fr.n
                    font.family: Theme.font
                    font.pixelSize: 12.5 * root.k
                    font.weight: Font.Bold
                    color: fr.sel ? "white" : "#111111"
                }
            }
            // тело рамки: щелчок — выбрать, тащить — двигать, правая кнопка — меню
            MouseArea {
                anchors.fill: parent
                enabled: !root.adding
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                cursorShape: root.editable ? Qt.SizeAllCursor : Qt.ArrowCursor
                onPressed: (m) => {
                    Chapter.selected = fr.n
                    if (m.button === Qt.RightButton) {
                        if (root.editable) root.openMenu(fr.n, mapToItem(root, m.x, m.y))
                        return
                    }
                    if (root.editable) root.beginDrag(fr.n, "move", fr.bx, fr.by, fr.bw, fr.bh, mapToItem(root, m.x, m.y))
                }
                onPositionChanged: (m) => root.moveDrag(mapToItem(root, m.x, m.y))
                onReleased: root.endDrag()
                onCanceled: root.cancel()
            }
            // ручки по углам у выбранной: тянуть — менять размер
            Repeater {
                model: fr.sel ? 4 : 0
                Item {
                    id: hd
                    required property int index
                    width: 16 * root.k; height: width
                    x: (index % 2 ? fr.width : 0) - width / 2
                    y: (index > 1 ? fr.height : 0) - height / 2
                    Rectangle {
                        anchors.centerIn: parent
                        width: 8.75 * root.k; height: width
                        radius: 1.9 * root.k
                        color: "white"
                        border.width: 1.9 * root.k
                        border.color: Theme.btn
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: root.editable && !root.adding
                        cursorShape: hd.index === 0 || hd.index === 3 ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                        onPressed: (m) => root.beginDrag(fr.n, String(hd.index), fr.bx, fr.by, fr.bw, fr.bh, mapToItem(root, m.x, m.y))
                        onPositionChanged: (m) => root.moveDrag(mapToItem(root, m.x, m.y))
                        onReleased: root.endDrag()
                        onCanceled: root.cancel()
                    }
                }
            }
        }
    }

    // ---- «Добавить фразу»: обвести текст мышью ----
    QtObject {
        id: draw
        property bool active: false
        property real sx: 0; property real sy: 0; property real ex: 0; property real ey: 0   // точки экрана, внутри страницы
        readonly property real x: Math.min(sx, ex)
        readonly property real y: Math.min(sy, ey)
        readonly property real w: Math.abs(ex - sx)
        readonly property real h: Math.abs(ey - sy)
    }
    function clampX(v) { return Math.max(page.originX, Math.min(page.originX + pageW * page.scale, v)) }
    function clampY(v) { return Math.max(page.originY, Math.min(page.originY + pageH * page.scale, v)) }
    MouseArea {
        anchors.fill: parent
        z: 10
        enabled: root.adding
        visible: root.adding
        cursorShape: Qt.CrossCursor
        onPressed: (m) => { draw.sx = draw.ex = root.clampX(m.x); draw.sy = draw.ey = root.clampY(m.y); draw.active = true }
        onPositionChanged: (m) => { if (draw.active) { draw.ex = root.clampX(m.x); draw.ey = root.clampY(m.y) } }
        onReleased: {
            if (!draw.active)
                return
            draw.active = false
            // меньше 8 точек экрана — это щелчок, а не рамка (как в старом Transbik)
            if (draw.w / root.k < 8 || draw.h / root.k < 8) {
                root.message("Рамка слишком маленькая. Зажми кнопку мыши и растяни рамку вокруг всего текста.")
                return
            }
            const x0 = Math.round(root.toPageX(draw.x)), y0 = Math.round(root.toPageY(draw.y))
            const x1 = Math.round(root.toPageX(draw.x + draw.w)), y1 = Math.round(root.toPageY(draw.y + draw.h))
            const err = Chapter.addPhrase(x0, y0, x1 - x0, y1 - y0)
            if (err === "small") { root.message("Рамка слишком маленькая. Зажми кнопку мыши и растяни рамку вокруг всего текста."); return }
            if (err === "models") root.message("Чтобы прочитать текст в рамке, нужна модель распознавания текста.")
            else if (err.length > 0) root.message(err)
            root.addDone()
        }
        onCanceled: draw.active = false
    }
    // новая рамка, пока её рисуют: пунктир и номер, который она получит
    Item {
        visible: draw.active
        z: 11
        x: draw.x; y: draw.y; width: draw.w; height: draw.h
        Rectangle { anchors.fill: parent; color: Qt.rgba(77 / 255, 148 / 255, 1, 0.10) }
        Shape {
            anchors.fill: parent
            ShapePath {
                strokeColor: Theme.acc
                strokeWidth: 1.5 * root.k
                strokeStyle: ShapePath.DashLine
                dashPattern: [3, 2]
                fillColor: "transparent"
                startX: 0.75 * root.k; startY: 0.75 * root.k
                PathLine { x: draw.w - 0.75 * root.k; y: 0.75 * root.k }
                PathLine { x: draw.w - 0.75 * root.k; y: draw.h - 0.75 * root.k }
                PathLine { x: 0.75 * root.k; y: draw.h - 0.75 * root.k }
                PathLine { x: 0.75 * root.k; y: 0.75 * root.k }
            }
        }
        Rectangle {
            x: -2 * root.k; y: -17 * root.k
            height: 15 * root.k
            width: num.implicitWidth + 10 * root.k
            radius: 3 * root.k
            color: Theme.acc
            Text {
                id: num
                anchors.centerIn: parent
                text: Chapter.nextNumber
                font.family: Theme.font
                font.pixelSize: 10 * root.k
                font.weight: Font.Bold
                color: "#111111"
            }
        }
    }

    // меню фразы (правая кнопка) — его показывает экран главы, p — точка в этом элементе
    signal menuRequested(int n, point p)
    function openMenu(n, p) { menuRequested(n, p) }
}
