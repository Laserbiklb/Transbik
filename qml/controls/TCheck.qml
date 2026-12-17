import QtQuick
import Transbik

// Галочка с подписью: 18 × 18, включена — синяя с белой галочкой, выключена — серая рамка (макет Controls).
Row {
    id: root
    property bool checked: false
    property string text
    signal toggled(bool on)
    spacing: 8
    Rectangle {
        anchors.verticalCenter: parent.verticalCenter
        width: 18; height: 18; radius: 5
        color: root.checked ? Theme.btn : "transparent"
        border.width: root.checked ? 0 : 1.5; border.color: Theme.faint
        Icon { visible: root.checked; anchors.centerIn: parent; path: "M5 12.5 L10 17 L19 7"; size: 12; stroke: 2.6; color: "#ffffff" }
    }
    TText { anchors.verticalCenter: parent.verticalCenter; text: root.text }
    // щелчок по галочке и по подписи
    TapHandler { cursorShape: Qt.PointingHandCursor; onTapped: root.toggled(!root.checked) }
}
