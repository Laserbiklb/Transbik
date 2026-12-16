import QtQuick
import QtQuick.Effects
import Transbik

// Карточка главы: картинка первой страницы, число страниц, имя папки, когда открывал,
// полоска из трёх отрезков (найдено, переведено, вставлено) и подпись состояния.
Rectangle {
    id: card
    required property int index
    required property string name
    required property string opened
    required property int pages
    required property real found
    required property real translated
    required property real inserted
    required property string status
    required property bool missing
    required property bool isOpen
    required property string thumb
    signal openRequested()
    signal removeRequested()
    signal relinkRequested()

    height: 170 + 12 + foot.height + 14
    radius: Theme.radiusLg
    color: Theme.panel
    activeFocusOnTab: !missing
    Keys.onReturnPressed: openRequested()
    Keys.onEnterPressed: openRequested()
    Keys.onSpacePressed: openRequested()
    Accessible.role: Accessible.Button
    Accessible.name: name
    HoverHandler { id: hover }

    // Щелчок по карточке — открыть главу
    MouseArea { anchors.fill: parent; enabled: !card.missing; onClicked: card.openRequested() }

    // Картинка первой страницы (скруглена сверху вместе с карточкой)
    Item {
        id: thumbBox
        width: parent.width; height: 170
        layer.enabled: true
        layer.effect: MultiEffect {
            maskEnabled: true
            maskSource: mask
            saturation: card.missing ? -1 : 0
            brightness: card.missing ? -0.55 : 0
        }
        Rectangle { anchors.fill: parent; color: Theme.paper }
        Image {
            anchors.fill: parent
            source: card.thumb
            sourceSize: Qt.size(480, 480)
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
            verticalAlignment: Image.AlignTop
        }
    }
    Item {
        id: mask
        width: thumbBox.width; height: thumbBox.height
        layer.enabled: true
        visible: false
        Rectangle { width: parent.width; height: parent.height + Theme.radiusLg; radius: Theme.radiusLg; color: "black" }
    }

    Rectangle {
        visible: card.isOpen
        x: 10; y: 10; width: openLabel.implicitWidth + 16; height: 20; radius: 6; color: Theme.btn
        TText { id: openLabel; anchors.centerIn: parent; text: "открыта сейчас"; size: 11; w: 700; color: "white" }
    }
    Rectangle {
        anchors.right: parent.right; anchors.rightMargin: 10; y: 10
        width: pagesLabel.implicitWidth + 14; height: 20; radius: 6; color: "#99000000"
        TText { id: pagesLabel; anchors.centerIn: parent; text: card.pages + " стр."; size: 11; w: 600; color: "white" }
    }
    Rectangle {
        visible: hover.hovered || card.activeFocus
        anchors.right: parent.right; anchors.rightMargin: 10; y: 170 - 10 - 26
        width: 26; height: 26; radius: 7
        color: closeArea.containsMouse ? "#d9000000" : "#99000000"
        Icon { anchors.centerIn: parent; path: Icons.close; size: 13; stroke: 2; color: "white" }
        MouseArea { id: closeArea; anchors.fill: parent; hoverEnabled: true; onClicked: card.removeRequested() }
        TToolTip { visible: closeArea.containsMouse; text: "Убрать из списка" }
    }

    Column {
        id: foot
        x: 14; y: 170 + 12
        width: parent.width - 28
        spacing: 6
        TText { width: parent.width; text: card.name; size: 14; w: 600; elide: Text.ElideRight; color: card.missing ? Theme.dim : Theme.text }
        TText { text: card.opened; size: 12; color: Theme.faint }
        Row {
            visible: !card.missing
            topPadding: 2
            spacing: 4
            Repeater {
                model: [card.found, card.translated, card.inserted]
                Rectangle {
                    required property real modelData
                    width: (foot.width - 8) / 3; height: 4; radius: 2
                    color: modelData >= 1 ? Theme.acc : modelData > 0 ? "#664d94ff" : Theme.raised
                }
            }
        }
        TText { visible: !card.missing; text: card.status; size: 12; color: Theme.dim }
        Row {
            visible: card.missing
            spacing: 6
            Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.warn; size: 13; stroke: 2; color: Theme.warn }
            TText { text: "Папка не найдена"; size: 12; color: Theme.warn }
        }
        Rectangle {
            visible: card.missing
            width: relinkLabel.implicitWidth + 20; height: 28; radius: 7
            color: relinkArea.pressed ? Theme.darker(Theme.raised) : relinkArea.containsMouse ? Theme.lighter(Theme.raised) : Theme.raised
            TText { id: relinkLabel; anchors.centerIn: parent; text: "Указать, где теперь папка"; size: 12; w: 600 }
            MouseArea { id: relinkArea; anchors.fill: parent; hoverEnabled: true; onClicked: card.relinkRequested() }
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.radiusLg
        color: "transparent"
        border.width: 2; border.color: Theme.acc
        visible: card.isOpen || card.activeFocus
    }
}
