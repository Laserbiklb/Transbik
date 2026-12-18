import QtQuick
import Transbik

// Шаг «Результат»: рамки фраз поверх страницы с плашкой номера. Рамка стоит там, где реально стоит перевод
// (у фразы без вставленного перевода — по рамке оригинала). Фраза без перевода — жёлтая пунктирная рамка.
// Выбранная — ярче и толще, с уголками. Щелчок по рамке выбирает фразу (двигать и тянуть — с правкой фразы).
// Лежит внутри PageView: координаты — точки элемента (точки экрана); k — точек экрана в одной точке окна.
Item {
    id: root
    required property Item page
    property real k: 1
    readonly property bool running: Chapter.running
    anchors.fill: parent

    Repeater {
        model: Chapter.pagePhrases
        Item {
            id: fr
            required property int n
            required property string kind
            required property string ru
            required property bool needs
            required property int bx
            required property int by
            required property int bw
            required property int bh
            required property var result
            readonly property bool sel: Chapter.selected === n
            readonly property bool missing: needs && ru.length === 0
            // рамка — с запасом 8 точек страницы вокруг букв, чтобы линия не ложилась на буквы (как в макете)
            // видна страница без перевода («Оригинал», «Сравнить», идёт «Старт») — рамка вокруг английского текста
            readonly property bool overOriginal: root.running || Chapter.view === "original" || Chapter.view === "compare"
            readonly property var box: result.box !== undefined && !overOriginal ? [result.box[0] - 8, result.box[1] - 8, result.box[2] + 16, result.box[3] + 16]
                                                                                 : [bx, by, bw, bh]
            // идёт «Старт»: видны только готовые фразы — зелёной рамкой с галочкой
            readonly property bool doneNow: root.running && result.run === "done"
            readonly property color col: doneNow ? Theme.ok : missing ? Theme.warn : sel ? Theme.btn : Theme.acc
            visible: kind !== "skip" && (!root.running || doneNow)
            x: Math.round(root.page.originX + box[0] * root.page.scale)
            y: Math.round(root.page.originY + box[1] * root.page.scale)
            width: Math.max(2, Math.round(box[2] * root.page.scale))
            height: Math.max(2, Math.round(box[3] * root.page.scale))
            z: sel ? 2 : 1
            Rectangle {
                visible: !fr.missing
                anchors.fill: parent
                radius: 3.8 * root.k
                color: Qt.rgba(fr.col.r, fr.col.g, fr.col.b, 0.07)
                border.width: (fr.sel ? 2.5 : 1.75) * root.k
                border.color: fr.col
            }
            DashedRect {
                visible: fr.missing
                anchors.fill: parent
                radius: 3.8 * root.k
                lineWidth: 1.75 * root.k
                dash: [2.86, 2.29]
                color: fr.col
                Rectangle { anchors.fill: parent; radius: 3.8 * root.k; color: Qt.rgba(fr.col.r, fr.col.g, fr.col.b, 0.07) }
            }
            Rectangle {
                visible: fr.doneNow
                x: fr.width - width / 2; y: -height / 2
                width: 16 * root.k; height: width; radius: width / 2; color: "#151515"
                Icon { anchors.centerIn: parent; path: Icons.check; size: 10 * root.k; stroke: 2.4; color: Theme.ok }
            }
            // номер фразы
            Rectangle {
                visible: !root.running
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
            MouseArea { anchors.fill: parent; enabled: !root.running; onPressed: Chapter.selected = fr.n }
            // уголки у выбранной (тянуть за них — с правкой фразы)
            Repeater {
                model: fr.sel && !root.running ? 4 : 0
                Rectangle {
                    required property int index
                    width: 8.75 * root.k; height: width
                    x: (index % 2 ? fr.width : 0) - width / 2
                    y: (index > 1 ? fr.height : 0) - height / 2
                    radius: 1.9 * root.k
                    color: "white"
                    border.width: 1.9 * root.k
                    border.color: Theme.btn
                }
            }
        }
    }
}
