import QtQuick
import QtQuick.Effects
import Transbik

// «Для поиска текста нужны модели» — по макету ModelsAsk. Enter — «Скачать», Esc — отмена.
// «Больше не спрашивать» — дальше качать без этого окна (выключается в настройках).
// То же окно для других моделей (умная заливка LaMa): свои заголовок, строка и вес.
FocusScope {
    id: root
    property string heading: "Для поиска текста нужны модели"
    property string sub: "Скачаются один раз в папку программы. Работать можно дальше — проценты внизу окна."
    property string itemTitle: "Поиск и распознавание текста"
    property string itemSub: "детектор текста и облачков + распознавание английского (PP-OCRv6)"
    property int mb: Models.findMb
    signal download()
    signal canceled()
    anchors.fill: parent
    visible: false
    z: 100
    function open() { dontAsk.checked = false; visible = true; forceActiveFocus() }
    function close() { visible = false }
    function accept() { close(); if (dontAsk.checked) Models.autoDownload = true; root.download() }
    function cancel() { close(); root.canceled() }
    Keys.onReturnPressed: accept()
    Keys.onEnterPressed: accept()
    Keys.onEscapePressed: cancel()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        id: box
        anchors.centerIn: parent
        width: Math.min(560, root.width - 80)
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
                        color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.13)
                        Icon { anchors.centerIn: parent; path: Icons.gpu; size: 18; stroke: 2; color: Theme.acc }
                    }
                    Column {
                        width: parent.width - 48 - 42
                        spacing: 4
                        TText { width: parent.width; text: root.heading; size: 17; w: 800; wrapMode: Text.WordWrap }
                        TText { width: parent.width; text: root.sub
                            color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.cancel() }
            }
            Column {
                x: 20; width: parent.width - 40
                topPadding: 12; bottomPadding: 16
                spacing: 12
                // что качается и сколько весит
                Rectangle {
                    width: parent.width; height: what.height + 24
                    radius: 8; color: Theme.raised
                    Column {
                        id: what
                        x: 12; y: 12; width: parent.width - 24 - mbText.width - 12
                        TText { text: root.itemTitle; w: 600 }
                        TText { width: parent.width; text: root.itemSub; size: 12; color: Theme.faint
                            wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight }
                    }
                    TText { id: mbText; anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                        text: "~ " + root.mb + " МБ"; w: 700 }
                }
                // «Больше не спрашивать»
                Item {
                    id: dontAsk
                    property bool checked: false
                    width: dontRow.implicitWidth; height: 20
                    activeFocusOnTab: true
                    Keys.onSpacePressed: checked = !checked
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: "Больше не спрашивать"
                    Accessible.checked: checked
                    Row {
                        id: dontRow
                        spacing: 10
                        Rectangle {
                            width: 18; height: 18; radius: 5
                            color: dontAsk.checked ? Theme.btn : "transparent"
                            border.width: dontAsk.checked ? 0 : 1.5; border.color: Theme.faint
                            Icon { anchors.centerIn: parent; visible: dontAsk.checked; path: Icons.check; size: 12; stroke: 2.4; color: "white" }
                        }
                        TText { anchors.verticalCenter: parent.verticalCenter; text: "Больше не спрашивать" }
                    }
                    MouseArea { anchors.fill: parent; onClicked: dontAsk.checked = !dontAsk.checked }
                }
                TText {
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                    lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Откуда: Hugging Face, при обрыве связи — зеркало. Недокачанное не теряется: следующая загрузка продолжит с того же места. Скачать заново или удалить — «Настройки → Модели и ускорение»."
                }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Отмена"; onClicked: root.cancel() }
                    TButton { kind: "primary"; text: "Скачать"; onClicked: root.accept() }
                }
            }
        }
    }
}
