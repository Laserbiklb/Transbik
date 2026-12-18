import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Поле ввода: фокус — синяя рамка, ошибка — красная; выделение текста — синим.
TextField {
    id: f
    property bool bad: false
    // пометка значения (предел веса: жёлтый — качество станет немного хуже, красный — заметно): рамка и буквы этим цветом
    property color warnColor: "transparent"
    readonly property bool warned: warnColor.a > 0
    implicitHeight: 32
    leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    color: warned ? warnColor : Theme.text
    placeholderTextColor: Theme.faint
    selectionColor: "#734d94ff"
    selectedTextColor: Theme.text
    font.family: Theme.font
    font.pixelSize: 13
    selectByMouse: true
    background: Rectangle {
        radius: Theme.radius
        color: Theme.raised
        border.width: f.bad || f.warned || f.activeFocus ? 1.5 : 0
        border.color: f.bad ? Theme.err : f.warned ? f.warnColor : Theme.acc
    }
}
