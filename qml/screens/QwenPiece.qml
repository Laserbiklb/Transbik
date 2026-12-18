import QtQuick
import Transbik

// Шаг «Результат», идёт «Старт»: кусок, который Qwen стирает сейчас, — синяя рамка с косой штриховкой и подписью
// сверху («Qwen · кусок 1 из 1 · шаг 13 из 25»), как в макете ResultRunning. Лежит внутри PageView.
Item {
    id: root
    required property Item page
    property real k: 1
    anchors.fill: parent
    readonly property var piece: Chapter.qwenPiece
    visible: Chapter.step === 3 && Chapter.running && piece.page !== undefined && piece.page === Chapter.page && page.pageSize.width > 0

    Rectangle {
        id: box
        x: Math.round(root.page.originX + (root.piece.x || 0) * root.page.scale)
        y: Math.round(root.page.originY + (root.piece.y || 0) * root.page.scale)
        width: Math.max(4, Math.round((root.piece.w || 0) * root.page.scale))
        height: Math.max(4, Math.round((root.piece.h || 0) * root.page.scale))
        radius: 3 * root.k
        color: "transparent"
        border.width: 2 * root.k; border.color: Theme.acc
        // штриховка 135°: полосы по 8 точек, ярче и бледнее
        Item {
            anchors.fill: parent; anchors.margins: parent.border.width
            clip: true
            Item {
                readonly property real d: Math.hypot(parent.width, parent.height)
                width: d; height: d
                anchors.centerIn: parent
                rotation: 45
                Column {
                    Repeater {
                        model: Math.ceil(parent.parent.d / (16 * root.k)) + 1
                        Column {
                            Rectangle { width: parent.parent.parent.d; height: 8 * root.k; color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.18) }
                            Rectangle { width: parent.parent.parent.d; height: 8 * root.k; color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.06) }
                        }
                    }
                }
            }
        }
        Rectangle {
            x: -2 * root.k; y: -20 * root.k
            width: label.implicitWidth + 14 * root.k; height: 18 * root.k
            radius: 4 * root.k
            color: Theme.acc
            TText { id: label; x: 7 * root.k; height: parent.height; verticalAlignment: Text.AlignVCenter
                text: root.piece.label || ""; size: 10 * root.k; w: 700; color: "#111111" }
        }
    }
}
