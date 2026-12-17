import QtQuick
import QtQuick.Effects
import Transbik

// «Ускорить на видеокарте NVIDIA?» — по макету CudaOffer. Показывается один раз (перед первым поиском, когда
// есть NVIDIA с подходящим драйвером). Enter — «Скачать», Esc и крестик — «Не сейчас».
FocusScope {
    id: root
    signal download()
    signal later()
    anchors.fill: parent
    visible: false
    z: 100
    function open() { visible = true; forceActiveFocus() }
    function close() { visible = false }
    function accept() { close(); root.download() }
    function cancel() { close(); root.later() }
    Keys.onReturnPressed: accept()
    Keys.onEnterPressed: accept()
    Keys.onEscapePressed: cancel()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        id: box
        anchors.centerIn: parent
        width: Math.min(600, root.width - 80)
        height: col.height
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
        Column {
            id: col
            width: parent.width
            // заголовок
            Item {
                width: parent.width; height: head.height + 18 + 4
                Row {
                    id: head
                    x: 20; y: 18
                    width: parent.width - 40
                    spacing: 12
                    Rectangle {
                        width: 36; height: 36; radius: 10
                        color: Qt.rgba(Theme.ok.r, Theme.ok.g, Theme.ok.b, 0.13)
                        Icon { anchors.centerIn: parent; path: Icons.gpu; size: 18; stroke: 2; color: Theme.ok }
                    }
                    Column {
                        width: parent.width - 48 - 42
                        spacing: 4
                        TText { width: parent.width; text: "Ускорить на видеокарте NVIDIA?"; size: 17; w: 800; wrapMode: Text.WordWrap }
                        TText { width: parent.width; text: "Нашёл видеокарту NVIDIA и подходящий драйвер. Дополнение CUDA ускорит в разы:"
                            color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.cancel() }
            }
            Column {
                x: 20; width: parent.width - 40
                topPadding: 12; bottomPadding: 16
                spacing: 12
                // что ускорится: две колонки
                Rectangle {
                    width: parent.width; height: grid.height + 24
                    radius: 8; color: Theme.raised
                    Grid {
                        id: grid
                        x: 12; y: 12
                        columns: 2; rowSpacing: 10; columnSpacing: 10
                        Repeater {
                            model: ["Поиск и распознавание текста", "Умная заливка LaMa", "«По объекту» (SAM)", "Улучшение картинок"]
                            Row {
                                required property string modelData
                                width: (box.width - 40 - 24 - 10) / 2
                                spacing: 10
                                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.check; size: 14; stroke: 2.2; color: Theme.ok }
                                TText { anchors.verticalCenter: parent.verticalCenter; width: parent.width - 24; text: parent.modelData; elide: Text.ElideRight }
                            }
                        }
                    }
                }
                Item {
                    width: parent.width; height: 16
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Скачать один раз"; color: Theme.dim }
                    TText { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: "~ " + Models.cudaGb + " ГБ"; w: 700 }
                }
                TText {
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                    lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Если в каком-то запуске CUDA не заработает, программа сама перейдёт на обычный путь — работа не теряется — и напишет «установлено, но не заработало». Это окно показывается один раз; скачать или удалить потом — «Настройки → Модели и ускорение»."
                }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Не сейчас"; onClicked: root.cancel() }
                    TButton { kind: "primary"; text: "Скачать · " + Models.cudaGb + " ГБ"; onClicked: root.accept() }
                }
            }
        }
    }
}
