import QtQuick
import Transbik

// Рамки фраз поверх страницы: синяя рамка и плашка с номером над левым верхним углом.
// Выбранная — ярче и толще, с ручками по углам. Щелчок по рамке выбирает фразу.
// Лежит внутри PageView: координаты — точки элемента (точки экрана); k — точек экрана в одной точке окна,
// чтобы толщина линий и размер плашек были как в макете при любом масштабе Windows.
Item {
    id: root
    required property Item page          // PageView
    property real k: 1
    anchors.fill: parent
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
            readonly property color col: sel ? Theme.btn : Theme.acc
            x: Math.round(root.page.originX + bx * root.page.scale)
            y: Math.round(root.page.originY + by * root.page.scale)
            width: Math.max(2, Math.round(bw * root.page.scale))
            height: Math.max(2, Math.round(bh * root.page.scale))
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
            // ручки по углам у выбранной
            Repeater {
                model: fr.sel ? 4 : 0
                Rectangle {
                    required property int index
                    width: 8.75 * root.k; height: width
                    radius: 1.9 * root.k
                    color: "white"
                    border.width: 1.9 * root.k
                    border.color: Theme.btn
                    x: (index % 2 ? fr.width : 0) - width / 2
                    y: (index > 1 ? fr.height : 0) - height / 2
                }
            }
            MouseArea { anchors.fill: parent; acceptedButtons: Qt.LeftButton; onClicked: Chapter.selected = fr.n }
        }
    }
}
