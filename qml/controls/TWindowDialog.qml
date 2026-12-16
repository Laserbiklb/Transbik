import QtQuick
import QtQuick.Effects
import Transbik

// Большое своё окно с вопросом: значок, заголовок, пояснение, содержимое и кнопки внизу.
// Esc и крестик — закрыть без решения.
FocusScope {
    id: root
    property string title
    property string text
    property string icon: Icons.folder
    property color iconColor: Theme.acc
    property real dialogWidth: 560
    default property alias content: body.data
    property alias buttons: foot.data
    signal closed()
    anchors.fill: parent
    visible: false
    z: 100

    function open() { visible = true; forceActiveFocus() }
    function close() { visible = false }
    function dismiss() { visible = false; closed() }
    Keys.onEscapePressed: dismiss()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(root.dialogWidth, root.width - 32)
        height: head.height + 22 + body.height + 28 + 61
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
        MouseArea { anchors.fill: parent }
        Row {
            id: head
            x: 20; y: 18
            width: parent.width - 40
            spacing: 12
            Rectangle {
                width: 36; height: 36; radius: 10
                color: Qt.rgba(root.iconColor.r, root.iconColor.g, root.iconColor.b, 0.13)
                Icon { anchors.centerIn: parent; path: root.icon; size: 18; stroke: 2; color: root.iconColor }
            }
            Column {
                width: parent.width - 48 - 42
                spacing: 4
                TText { width: parent.width; text: root.title; size: 17; w: 800; wrapMode: Text.WordWrap }
                TText { width: parent.width; visible: root.text.length > 0; text: root.text; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
            }
            IconButton { icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.dismiss() }
        }
        Column {
            id: body
            x: 20; y: head.y + head.height + 4 + 12
            width: parent.width - 40
            spacing: 12
        }
        Rectangle { y: parent.height - 61; width: parent.width; height: 1; color: Theme.line }
        Row {
            id: foot
            anchors.right: parent.right; anchors.rightMargin: 20
            anchors.bottom: parent.bottom; anchors.bottomMargin: 13
            spacing: 10
        }
    }
}
