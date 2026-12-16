import QtQuick
import QtQuick.Effects
import Transbik

// Своё окно с вопросом или предупреждением. Enter — основная кнопка, Esc — отмена.
FocusScope {
    id: root
    property string title
    property string text
    property string icon: Icons.warn
    property color iconColor: Theme.warn
    property string primaryText
    property string cancelText: "Отмена"
    signal accepted()
    signal rejected()
    anchors.fill: parent
    visible: false
    z: 100

    function open() { visible = true; forceActiveFocus() }
    function accept() { visible = false; accepted() }
    function reject() { visible = false; rejected() }
    Keys.onReturnPressed: accept()
    Keys.onEnterPressed: accept()
    Keys.onEscapePressed: reject()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        anchors.centerIn: parent
        width: 440
        height: head.height + 18 + 8 + 59
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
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
                width: parent.width - 48
                spacing: 4
                TText { width: parent.width; text: root.title; size: 17; w: 800; wrapMode: Text.WordWrap }
                TText { width: parent.width; text: root.text; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight }
            }
        }
        Rectangle { y: parent.height - 59; width: parent.width; height: 1; color: Theme.line }
        Row {
            anchors.right: parent.right; anchors.rightMargin: 20
            anchors.bottom: parent.bottom; anchors.bottomMargin: 12
            spacing: 10
            TButton { text: root.cancelText; onClicked: root.reject() }
            TButton { kind: "primary"; text: root.primaryText; onClicked: root.accept() }
        }
    }
}
