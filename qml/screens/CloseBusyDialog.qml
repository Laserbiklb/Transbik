import QtQuick
import QtQuick.Effects
import Transbik

// «Закрыть программу?» во время работы — по макету CloseBusy.
// Esc и Enter — «Не закрывать» (случайное нажатие не останавливает работу).
// Работа закончилась, пока окно открыто, — программа закрывается сама (её ведь и хотели закрыть).
FocusScope {
    id: root
    signal closeAndStop()
    property string title          // что идёт: «Поиск текста, стр. 3 из 11»
    property real part: 0          // 0…1
    property string eta
    anchors.fill: parent
    visible: false
    z: 300
    function open() { visible = true; forceActiveFocus() }
    function close() { visible = false }
    Keys.onReturnPressed: close()
    Keys.onEnterPressed: close()
    Keys.onEscapePressed: close()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(540, root.width - 80)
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
                        TText { width: parent.width; text: "Закрыть программу?"; size: 17; w: 800; wrapMode: Text.WordWrap }
                        TText { width: parent.width; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
                            text: "Сейчас идёт работа: «" + root.title + "». Если закрыть программу, она остановится — запустишь потом заново." }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Не закрывать"; onClicked: root.close() }
            }
            Column {
                x: 20; width: parent.width - 40
                topPadding: 12; bottomPadding: 16
                spacing: 12
                TText {
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                    lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Уже сделанные страницы и чистка лежат в проекте и не пропадут. Если идёт скачивание — оно прервётся, а скачанное продолжится с того же места."
                }
                Row {
                    spacing: 10
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 240; height: 6; radius: 3; color: Theme.raised
                        Rectangle { width: parent.width * Math.max(0, Math.min(1, root.part)); height: 6; radius: 3; color: Theme.acc }
                    }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: root.eta; size: 12; color: Theme.dim; visible: root.eta.length > 0 }
                }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Не закрывать"; onClicked: root.close() }
                    TButton { kind: "danger"; text: "Закрыть и остановить"; onClicked: { root.close(); root.closeAndStop() } }
                }
            }
        }
    }
}
