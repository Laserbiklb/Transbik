import QtQuick
import QtQuick.Effects
import Transbik

// Всплывает на несколько секунд с действием и полосой времени: «Вернуть · 5 с».
Rectangle {
    id: toast
    property string text
    property string action
    property int seconds: 5
    property string icon                  // значок слева (галочка у «Собран …»)
    property bool countdown: true         // «Вернуть · 5 с» и полоса времени; false — просто действие
    property real remain: 1   // доля оставшегося времени
    signal actionClicked()
    signal expired()

    width: row.implicitWidth + 28
    height: 48
    radius: 10
    color: Theme.raised
    opacity: 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: Theme.motion } }

    function show(message) { text = message; opacity = 1; timer.restart() }
    function hide() { timer.stop(); opacity = 0 }

    RectangularShadow { anchors.fill: parent; z: -1; offset.y: 14; blur: 40; radius: parent.radius; color: "#8c000000" }
    NumberAnimation {
        id: timer
        target: toast; property: "remain"; from: 1; to: 0
        duration: toast.seconds * 1000
        onFinished: { toast.opacity = 0; toast.expired() }
    }
    Row {
        id: row
        x: 16
        anchors.verticalCenter: parent.verticalCenter
        spacing: 14
        Icon { visible: toast.icon.length > 0; anchors.verticalCenter: parent.verticalCenter; path: toast.icon; size: 15; stroke: 2; color: Theme.ok }
        TText { anchors.verticalCenter: parent.verticalCenter; text: toast.text }
        Item {
            width: act.implicitWidth + 20; height: 28
            Rectangle { anchors.fill: parent; radius: 7; color: aa.containsMouse ? "#1f4d94ff" : "transparent" }
            TText { id: act; anchors.centerIn: parent; text: toast.countdown ? toast.action + " · " + Math.max(1, Math.ceil(toast.remain * toast.seconds)) + " с" : toast.action; w: 700; color: Theme.acc }
            MouseArea { id: aa; anchors.fill: parent; hoverEnabled: true; onClicked: { toast.hide(); toast.actionClicked() } }
        }
    }
    Rectangle { visible: toast.countdown; x: 6; anchors.bottom: parent.bottom; height: 2; width: (parent.width - 12) * toast.remain; color: Theme.acc }
}
