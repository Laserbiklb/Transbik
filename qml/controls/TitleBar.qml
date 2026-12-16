import QtQuick
import Transbik

// Своя полоса заголовка в цветах программы: значок, название, настройки, свернуть / развернуть / закрыть.
Rectangle {
    id: bar
    required property Window window
    readonly property bool maximized: window.visibility === Window.Maximized
    signal settingsClicked()
    height: Theme.titleBar
    color: Theme.deep

    // Перетаскивание окна за пустое место; двойной щелчок — развернуть. На Windows это делает сама система.
    MouseArea {
        anchors.fill: parent
        enabled: !App.systemChrome
        onPressed: bar.window.startSystemMove()
        onDoubleClicked: bar.maximized ? bar.window.showNormal() : bar.window.showMaximized()
    }

    Row {
        x: 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: 12
        // Значок программы: синяя плашка и белая «Т»
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 20.6; height: 20.6; radius: 4.8
            color: Theme.btn
            Rectangle { x: 5.3; y: 5; width: 10; height: 2.75; radius: 0.5; color: "white" }
            Rectangle { x: 8.93; y: 5; width: 2.75; height: 10.65; radius: 0.5; color: "white" }
        }
        TText { anchors.verticalCenter: parent.verticalCenter; text: "Transbik 2"; w: 700 }
    }

    component WinButton: Item {
        id: wb
        property string icon
        property string label
        property bool danger: false
        // system: кнопку ведёт Windows, состояние приходит снаружи
        property bool system: false
        property bool systemHot: false
        property bool systemDown: false
        readonly property bool hot: system ? systemHot : wa.containsMouse
        readonly property bool down: system ? systemDown : wa.pressed
        signal clicked()
        width: 46; height: Theme.titleBar
        Accessible.role: Accessible.Button
        Accessible.name: label
        Rectangle {
            anchors.fill: parent
            color: wb.danger ? (wb.down ? "#b3323c" : wb.hot ? "#e0434d" : "transparent")
                             : (wb.down ? Theme.hover : wb.hot ? Theme.raised : "transparent")
            Behavior on color { ColorAnimation { duration: Theme.motion } }
        }
        Icon { anchors.centerIn: parent; path: wb.icon; size: 14; stroke: 1.4; color: wb.hot ? (wb.danger ? "#ffffff" : Theme.text) : Theme.dim }
        MouseArea { id: wa; anchors.fill: parent; enabled: !wb.system; hoverEnabled: true; onClicked: wb.clicked() }
        TToolTip { visible: wb.hot && !App.systemChrome; text: wb.label }
    }

    Row {
        id: right
        anchors.right: parent.right
        height: parent.height
        spacing: 12
        IconButton { id: settingsBtn; anchors.verticalCenter: parent.verticalCenter; icon: Icons.settings; iconSize: 17; tip: "Настройки"; onClicked: bar.settingsClicked() }
        Row {
            WinButton { id: minBtn; icon: Icons.minus; label: "Свернуть"; onClicked: bar.window.showMinimized() }
            WinButton {
                id: maxBtn
                icon: bar.maximized ? Icons.restore : Icons.max
                label: bar.maximized ? "Свернуть в окно" : "Развернуть"
                // На Windows кнопку ведёт система (меню раскладок Windows 11), программа только рисует её состояние.
                system: App.systemChrome
                systemHot: App.maxHovered
                systemDown: App.maxPressed
                onClicked: bar.maximized ? bar.window.showNormal() : bar.window.showMaximized()
            }
            WinButton { id: closeBtn; icon: Icons.close; label: "Закрыть"; danger: true; onClicked: bar.window.close() }
        }
    }

    Component.onCompleted: App.setTitleBarItems(bar, maxBtn, [settingsBtn, minBtn, closeBtn])
}
