import QtQuick
import Transbik

// Карточка раздела настроек: заголовок и содержимое столбиком.
Rectangle {
    property string title
    default property alias content: col.data
    width: parent ? parent.width : 0
    height: col.height + 36
    radius: 12
    color: Theme.panel
    Column {
        id: col
        x: 20; y: 18
        width: parent.width - 40
        spacing: 12
        TText { text: parent.parent.title; size: 14; w: 700 }
    }
}
