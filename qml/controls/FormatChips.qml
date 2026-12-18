import QtQuick
import Transbik

// Форматы готовых файлов плашками с галочкой: PNG, JPG, WebP, PSD со слоями (макеты SetOutput и ChapterLang).
// Последнюю галочку не снять — хоть один формат нужен.
Row {
    id: root
    property var o: ({})
    signal toggled(string key, bool on)
    readonly property int count: (o.png ? 1 : 0) + (o.jpg ? 1 : 0) + (o.webp ? 1 : 0) + (o.psd ? 1 : 0)
    spacing: 8
    Repeater {
        model: [{ k: "png", t: "PNG" }, { k: "jpg", t: "JPG" }, { k: "webp", t: "WebP" }, { k: "psd", t: "PSD со слоями" }]
        Rectangle {
            id: chip
            required property var modelData
            readonly property bool on: root.o[modelData.k] === true
            width: cr.implicitWidth + 24; height: 30
            radius: 8
            color: on ? Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.10) : ca.containsMouse ? Theme.hover : Theme.raised
            border.width: on ? 1 : 0
            border.color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.6)
            Row {
                id: cr
                anchors.centerIn: parent
                spacing: 8
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18; height: 18; radius: 5
                    color: chip.on ? Theme.btn : "transparent"
                    border.width: chip.on ? 0 : 1.5
                    border.color: Theme.faint
                    Icon { anchors.centerIn: parent; visible: chip.on; path: Icons.check; size: 12; stroke: 2.4; color: "white" }
                }
                TText { anchors.verticalCenter: parent.verticalCenter; text: chip.modelData.t; w: 600; color: chip.on ? Theme.text : Theme.dim }
            }
            MouseArea {
                id: ca
                anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                onClicked: if (!chip.on || root.count > 1) root.toggled(chip.modelData.k, !chip.on)
            }
            Accessible.role: Accessible.CheckBox
            Accessible.name: chip.modelData.t
            Accessible.checked: chip.on
        }
    }
}
