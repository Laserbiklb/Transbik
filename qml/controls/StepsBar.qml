import QtQuick
import Transbik

// Цепочка шагов: 1 Найти текст → 2 Перевод → 3 Результат → 4 Мастерская.
// Пройденный — с галочкой, открытый — выделен. Сам переход на шаг ничего не запускает.
Rectangle {
    id: bar
    property int current: 1
    property var done: []          // номера пройденных шагов
    property var available: [1]    // шаги, которые уже есть в программе
    signal picked(int step)
    readonly property var names: ["Найти текст", "Перевод", "Результат", "Мастерская"]
    height: 36
    width: row.implicitWidth + 6
    radius: 10
    color: "#1b1b1b"
    Row {
        id: row
        x: 3; y: 3
        spacing: 2
        Repeater {
            model: 4
            Rectangle {
                id: st
                required property int index
                readonly property int num: index + 1
                readonly property bool cur: bar.current === num
                readonly property bool isDone: !cur && bar.done.indexOf(num) >= 0
                readonly property bool can: bar.available.indexOf(num) >= 0
                height: 30
                width: label.implicitWidth + (cur ? 28 : 24)
                radius: 7
                color: cur ? Theme.raised : (can && sa.containsMouse ? "#262626" : "transparent")
                Row {
                    id: label
                    anchors.centerIn: parent
                    spacing: st.cur ? 8 : 7
                    Icon { visible: st.isDone; anchors.verticalCenter: parent.verticalCenter; path: Icons.check; size: 14; stroke: 2.2; color: Theme.ok }
                    TText { visible: !st.isDone; anchors.verticalCenter: parent.verticalCenter; text: st.num; w: st.cur ? 700 : 500; color: st.cur ? Theme.acc : Theme.faint }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: bar.names[st.index]; w: st.cur ? 700 : 500; color: st.cur ? Theme.text : Theme.dim }
                }
                MouseArea { id: sa; anchors.fill: parent; hoverEnabled: true; onClicked: if (st.can) bar.picked(st.num) }
            }
        }
    }
}
