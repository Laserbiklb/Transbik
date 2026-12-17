import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Свой выпадающий список: галочка у выбранного, подсветка под мышью, стрелки, Enter, Esc, первая буква.
// Не выходит за край окна — открывается вверх, если внизу мало места.
ComboBox {
    id: c
    implicitHeight: 32
    implicitWidth: 120
    property int weight: 400          // насыщенность текста в поле (в списке частей шага «Перевод» — 600)
    property int indicatorRight: 8    // отступ стрелки от правого края
    font.family: Theme.font
    font.pixelSize: 13
    background: Rectangle {
        radius: Theme.radius
        color: c.hovered || c.popup.visible ? Theme.hover : Theme.raised
        border.width: c.visualFocus ? 1.5 : 0
        border.color: Theme.acc
        Behavior on color { ColorAnimation { duration: Theme.motion } }
    }
    contentItem: TText { leftPadding: 10; rightPadding: 26; text: c.displayText; w: c.weight; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight }
    indicator: Icon { x: c.width - 14 - c.indicatorRight; y: (c.height - 14) / 2; path: Icons.down; size: 14 }
    delegate: ItemDelegate {
        id: d
        required property int index
        required property var modelData
        width: ListView.view.width
        height: 28
        padding: 0
        highlighted: c.highlightedIndex === index
        contentItem: Row {
            leftPadding: 8
            spacing: 8
            Item { width: 14; height: 28; Icon { anchors.centerIn: parent; visible: c.currentIndex === d.index; path: Icons.check; size: 12; stroke: 2.2; color: Theme.acc } }
            TText { height: 28; verticalAlignment: Text.AlignVCenter; text: d.modelData }
        }
        background: Rectangle { radius: 6; color: d.highlighted ? "#294d94ff" : "transparent" }
    }
    popup: Popup {
        readonly property real below: c.height + 4
        y: {
            const win = c.Window.window
            if (!win) return below
            return c.mapToItem(null, 0, below).y + height > win.height - 8 ? -height - 4 : below
        }
        width: Math.max(c.width, 160)
        height: Math.min(list.contentHeight + 10, 330)
        padding: 5
        enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.motion } }
        contentItem: ListView { id: list; clip: true; model: c.popup.visible ? c.delegateModel : null; currentIndex: c.highlightedIndex }
        background: Rectangle { radius: 10; color: Theme.raised; border.width: 1; border.color: "#3d3d3d" }
    }
}
