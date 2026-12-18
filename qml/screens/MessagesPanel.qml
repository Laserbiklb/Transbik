import QtQuick
import QtQuick.Controls.Basic
import Transbik

// «Сообщения» (кнопка внизу справа): всё, что программа сообщила по этой главе, новые сверху — ошибки красным,
// предупреждения жёлтым, успехи с галочкой; вторая вкладка — «Ход последней работы» (этапы последнего запуска).
Popup {
    id: root
    property bool log: false            // открыта вкладка «Ход последней работы»
    function show(logTab) { log = logTab === true; open() }
    width: 470; height: 560
    padding: 0
    background: Rectangle { radius: 14; color: Theme.panel }
    contentItem: Item {
        Item {
            id: head
            width: parent.width; height: 51
            Segmented {
                x: 12; anchors.verticalCenter: parent.verticalCenter
                itemHeight: 24
                items: [{ text: "Сообщения " + Chapter.messages.length, value: false }, { text: "Ход последней работы", value: true }]
                value: root.log
                onPicked: (v) => root.log = v
            }
            IconButton { anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; icon: Icons.close; tip: "Закрыть"; onClicked: root.close() }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.line }
        }
        // ---- сообщения ----
        ListView {
            visible: !root.log
            y: head.height; width: parent.width; height: parent.height - head.height - foot.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: Chapter.messages
            delegate: Item {
                required property var modelData
                width: ListView.view.width
                height: Math.max(msgCol.implicitHeight, 19) + 21
                Icon { x: 12; y: 12; size: 14; stroke: 2.2
                    path: modelData.kind === "ok" ? Icons.check : modelData.kind === "info" ? Icons.msg : Icons.tri
                    color: modelData.kind === "ok" ? Theme.ok : modelData.kind === "warn" ? Theme.warn : modelData.kind === "error" ? Theme.err : Theme.dim }
                Column {
                    id: msgCol
                    x: 36; y: 10; width: parent.width - 36 - 12 - time.width - 10
                    spacing: 4
                    TText { width: parent.width; text: modelData.text; wrapMode: Text.WordWrap; lineHeight: 1.45 * 13; lineHeightMode: Text.FixedHeight }
                    TText { visible: modelData.hint.length > 0; width: parent.width; text: "Что сделать: " + modelData.hint; size: 12; color: Theme.dim
                        wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight }
                }
                TText { id: time; anchors.right: parent.right; anchors.rightMargin: 12; y: 12; text: modelData.time; size: 12; color: Theme.faint; font.features: { "tnum": 1 } }
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.line }
            }
            TText { visible: Chapter.messages.length === 0; x: 12; y: 14; text: "Сообщений нет."; color: Theme.faint }
        }
        // ---- ход последней работы, новые сверху ----
        ListView {
            visible: root.log
            y: head.height; width: parent.width; height: parent.height - head.height - foot.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: Chapter.runLog.slice().reverse()
            delegate: Row {
                required property var modelData
                x: 12; height: 30; spacing: 10
                TText { anchors.verticalCenter: parent.verticalCenter; text: modelData.time; size: 12; color: Theme.faint; font.features: { "tnum": 1 } }
                TText { anchors.verticalCenter: parent.verticalCenter; width: root.width - 100; elide: Text.ElideRight; text: modelData.text; size: 12
                    color: modelData.kind === "error" ? Theme.err : Theme.dim }
            }
            footer: TText { x: 12; height: 30; verticalAlignment: Text.AlignVCenter; text: Chapter.runLog.length > 0 ? "Этапы последнего запуска, новые сверху" : "Работы ещё не было."
                size: 11; color: Theme.faint }
        }
        Item {
            id: foot
            anchors.bottom: parent.bottom; width: parent.width; height: 53
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            TButton { x: 12; anchors.verticalCenter: parent.verticalCenter; text: "Очистить"; on: Chapter.messages.length > 0; onClicked: Chapter.clearMessages() }
            // отчёт об ошибке — отдельной частью (макет Report)
            TButton { anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; kind: "primary"; text: "Собрать отчёт об ошибке"; on: false }
        }
    }
}
