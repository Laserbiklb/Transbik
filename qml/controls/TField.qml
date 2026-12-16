import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Поле ввода: фокус — синяя рамка, ошибка — красная; выделение текста — синим.
TextField {
    id: f
    property bool bad: false
    implicitHeight: 32
    leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    color: Theme.text
    placeholderTextColor: Theme.faint
    selectionColor: "#734d94ff"
    selectedTextColor: Theme.text
    font.family: Theme.font
    font.pixelSize: 13
    selectByMouse: true
    background: Rectangle {
        radius: Theme.radius
        color: Theme.raised
        border.width: f.bad || f.activeFocus ? 1.5 : 0
        border.color: f.bad ? Theme.err : Theme.acc
    }
}
