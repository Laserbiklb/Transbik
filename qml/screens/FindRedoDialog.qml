import QtQuick
import QtQuick.Effects
import Transbik

// «Искать текст заново на всех страницах?» — по макету FindRedo. Enter — «Искать заново», Esc — отмена.
FocusScope {
    id: root
    signal redoAll()
    signal findNew()
    anchors.fill: parent
    visible: false
    z: 100
    function open() { visible = true; forceActiveFocus() }
    function close() { visible = false }
    Keys.onReturnPressed: { close(); redoAll() }
    Keys.onEnterPressed: { close(); redoAll() }
    Keys.onEscapePressed: close()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        id: box
        anchors.centerIn: parent
        width: Math.min(580, root.width - 80)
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
                        color: Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.13)
                        Icon { anchors.centerIn: parent; path: Icons.redo; size: 18; stroke: 2; color: Theme.warn }
                    }
                    Column {
                        width: parent.width - 48 - 42
                        spacing: 4
                        TText { width: parent.width; text: "Искать текст заново на всех страницах?"; size: 17; w: 800; wrapMode: Text.WordWrap }
                        TText { width: parent.width; text: "Все фразы найдутся с нуля, нумерация начнётся сначала."; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 14; tip: "Закрыть"; onClicked: root.close() }
            }
            // предупреждения
            Column {
                x: 20; width: parent.width - 40
                topPadding: 12; bottomPadding: 16
                spacing: 12
                Column {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: ["Номера фраз изменятся — перевод придётся вставить ещё раз.",
                                "Рамки, поправленные и добавленные вручную, найдутся заново по-своему.",
                                "Ctrl+Z вернёт главу как до поиска — со старыми номерами и переводом."]
                        Row {
                            required property string modelData
                            width: parent.width
                            height: Math.max(21.5, implicitHeight)   // как в макете: иконка в строке стоит на базовой линии и делает строку выше
                            spacing: 10
                            Icon { y: 2; path: Icons.warn; size: 14; color: Theme.warn }
                            TText { width: parent.width - 24; text: parent.modelData; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
                        }
                    }
                }
                TText {
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                    lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Если добавились или поменялись только некоторые страницы — «Найти на новых»: номера найденных фраз сохранятся."
                }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Найти на новых"; onClicked: { root.close(); root.findNew() } }
                    TButton { text: "Отмена"; onClicked: root.close() }
                    TButton { kind: "danger"; text: "Искать заново"; onClicked: { root.close(); root.redoAll() } }
                }
            }
        }
    }
}
