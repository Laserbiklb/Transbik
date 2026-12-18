import QtQuick
import Transbik

// Строка состояния внизу окна. Слева — последнее сообщение (успех — с галочкой) или идущая работа:
// что делается, полоса, «осталось ≈», «Стоп». Справа — кто считает (видеокарта или процессор).
Rectangle {
    id: bar
    property string text
    property bool bright: false
    property bool ok: false
    property bool busy: false
    property string busyTitle
    property real busyPart: 0          // 0…1
    property string busyEta
    property string device
    property bool error: false         // сообщение об ошибке — красным, со значком
    property bool messagesButton: false
    signal stopClicked()
    signal messagesClicked()
    height: Theme.statusBar
    color: Theme.deep
    Row {
        visible: !bar.busy
        x: 12; anchors.verticalCenter: parent.verticalCenter
        spacing: 6
        Icon { visible: bar.ok || bar.error; anchors.verticalCenter: parent.verticalCenter; path: bar.error ? Icons.tri : Icons.check; size: 14; stroke: 2.2
            color: bar.error ? Theme.err : Theme.ok }
        TText { anchors.verticalCenter: parent.verticalCenter; text: bar.text; size: 12; color: bar.error ? Theme.err : bar.bright || bar.ok ? Theme.text : Theme.dim }
    }
    Row {
        visible: bar.busy
        x: 12; anchors.verticalCenter: parent.verticalCenter
        spacing: 12
        TText { anchors.verticalCenter: parent.verticalCenter; text: bar.busyTitle; size: 12; color: Theme.text }
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 180; height: 4; radius: 2; color: Theme.raised
            Rectangle { width: Math.max(4, parent.width * Math.min(1, bar.busyPart)); height: 4; radius: 2; color: Theme.acc
                Behavior on width { NumberAnimation { duration: 300; easing.type: Easing.OutCubic } } }
        }
        TText { anchors.verticalCenter: parent.verticalCenter; visible: bar.busyEta.length > 0; text: bar.busyEta; size: 12; color: Theme.dim }
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: stopRow.implicitWidth + 16; height: 22; radius: 6
            color: stopArea.containsMouse ? Theme.hover : Theme.raised
            Row { id: stopRow; anchors.centerIn: parent; spacing: 5
                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.stop; size: 10; filled: true; color: Theme.text }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "Стоп"; size: 11; w: 600 } }
            MouseArea { id: stopArea; anchors.fill: parent; hoverEnabled: true; onClicked: bar.stopClicked() }
        }
    }
    Row {
        anchors.right: parent.right; anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: 12
        Row {
            visible: bar.device.length > 0
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.gpu; size: 14 }
            TText { anchors.verticalCenter: parent.verticalCenter; text: bar.device; size: 12; color: Theme.dim }
        }
        Rectangle {
            visible: bar.messagesButton
            anchors.verticalCenter: parent.verticalCenter
            width: msgRow.implicitWidth + 16; height: 22; radius: 6
            color: msgArea.containsMouse ? Theme.hover : "transparent"
            Row { id: msgRow; anchors.centerIn: parent; spacing: 6
                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.msg; size: 14 }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "Сообщения"; size: 12; w: 500; color: Theme.dim } }
            MouseArea { id: msgArea; anchors.fill: parent; hoverEnabled: true; onClicked: bar.messagesClicked() }
        }
    }
}
