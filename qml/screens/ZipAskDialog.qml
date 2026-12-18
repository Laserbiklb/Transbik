import QtQuick
import QtQuick.Effects
import Transbik

// «Собрать zip», а в «Готово» записано не всё (макет Zip): «Сначала сделать «Релиз»?» —
// «Собрать без них» / «Отмена» / «Релиз и zip». Enter — «Релиз и zip», Esc — отмена.
FocusScope {
    id: root
    property string ext: "png"
    property int count: 0                   // незаписанных страниц
    signal withoutThem(string ext)
    signal releaseFirst(string ext)
    anchors.fill: parent
    visible: false
    z: 100
    function open(e, n) { ext = e; count = n; visible = true; forceActiveFocus() }
    function close() { visible = false }
    function plural(n, one, few, many) { const a = n % 10, b = n % 100; return a === 1 && b !== 11 ? one : a >= 2 && a <= 4 && (b < 12 || b > 14) ? few : many }
    Keys.onReturnPressed: { close(); root.releaseFirst(ext) }
    Keys.onEnterPressed: { close(); root.releaseFirst(ext) }
    Keys.onEscapePressed: close()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(520, root.width - 80)
        height: col.height
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
        Column {
            id: col
            width: parent.width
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
                        Icon { anchors.centerIn: parent; path: Icons.warn; size: 18; stroke: 2; color: Theme.warn }
                    }
                    Column {
                        width: parent.width - 48 - 42
                        spacing: 4
                        TText { text: "Сначала сделать «Релиз»?"; size: 17; w: 800 }
                        TText { width: parent.width; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
                            text: "В «Готово» ещё не " + root.plural(root.count, "записана", "записаны", "записаны") + " " + root.count + " "
                                  + root.plural(root.count, "изменённая страница", "изменённые страницы", "изменённых страниц")
                                  + ". Zip собирается из того, что лежит в папке «Готово»." }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.close() }
            }
            Item {
                width: parent.width; height: note.height + 12 + 16
                TText { id: note; x: 20; y: 12; width: parent.width - 40; wrapMode: Text.WordWrap; size: 12; color: Theme.faint
                    lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Zip сам не собирается и не обновляется — только по этой кнопке. Он ляжет в «Готово» рядом со страницами." }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Собрать без них"; onClicked: { root.close(); root.withoutThem(root.ext) } }
                    TButton { text: "Отмена"; onClicked: root.close() }
                    TButton { kind: "primary"; text: "Релиз и zip"; onClicked: { root.close(); root.releaseFirst(root.ext) } }
                }
            }
        }
    }
}
