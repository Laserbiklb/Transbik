import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import Transbik

// Своя полоса заголовка в цветах программы: значок, название, настройки, свернуть / развернуть / закрыть.
Rectangle {
    id: bar
    required property Window window
    readonly property bool maximized: window.visibility === Window.Maximized
    property bool chapter: false        // открыт экран главы
    property string chapterName
    property string saveState: "saved"  // saved | dirty | saving
    property int step: 1
    property var minimize: null         // своя замена сворачиванию (окно настроек сворачивается в плашку главного окна)
    property string plainTitle          // не пусто — простая полоса другого окна: значок, название, кнопки окна
    signal settingsClicked()
    signal releaseClicked()
    signal readyFolderClicked()           // меню у «Релиз»: «Папка с готовыми»
    signal zipClicked(string ext)         // «Собрать zip» в этом формате
    signal formatsClicked()               // «Форматы этой главы…»
    function openReleaseMenu(sub) { relMenu.open(); if (sub) zipSub.open() }     // для проверки (--dev-action zip-menu)
    property int releaseCount: 0
    property bool busy: false
    signal homeClicked()
    signal folderClicked()
    signal stepPicked(int step)
    property bool canUndo: false
    property bool canRedo: false
    signal undoClicked()
    signal redoClicked()
    height: Theme.titleBar
    color: Theme.deep

    // Перетаскивание окна за пустое место; двойной щелчок — развернуть. На Windows это делает сама система.
    MouseArea {
        anchors.fill: parent
        enabled: App.ownFrame && !App.systemChrome
        onPressed: bar.window.startSystemMove()
        onDoubleClicked: bar.maximized ? bar.window.showNormal() : bar.window.showMaximized()
    }

    Row {
        id: left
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
        TText { visible: !bar.chapter; anchors.verticalCenter: parent.verticalCenter; text: bar.plainTitle.length > 0 ? bar.plainTitle : "Transbik 2"; w: 700 }
        IconButton { id: homeBtn; visible: bar.chapter; anchors.verticalCenter: parent.verticalCenter; icon: Icons.home; iconSize: 17; tip: "Недавние главы"; onClicked: bar.homeClicked() }
        // Имя главы: щелчок открывает в Проводнике папку, где лежит комикс
        Rectangle {
            id: nameBtn
            visible: bar.chapter
            anchors.verticalCenter: parent.verticalCenter
            height: 30; width: nameRow.implicitWidth
            radius: 8
            color: nameArea.containsMouse ? Theme.raised : "transparent"
            Behavior on color { ColorAnimation { duration: Theme.motion } }
            Accessible.role: Accessible.Button
            Accessible.name: "Открыть папку главы"
            Row {
                id: nameRow
                height: 30
                leftPadding: 10; rightPadding: 10
                spacing: 6
                TText { anchors.verticalCenter: parent.verticalCenter; text: bar.chapterName; w: 600 }
                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.down; size: 14 }
            }
            MouseArea { id: nameArea; anchors.fill: parent; hoverEnabled: true; onClicked: bar.folderClicked() }
            TToolTip { visible: nameArea.containsMouse; text: "Открыть папку главы" }
        }
        Item { visible: bar.chapter; width: 5; height: 18; anchors.verticalCenter: parent.verticalCenter; Rectangle { x: 2; width: 1; height: 18; color: Theme.line } }
        // Отменить / вернуть
        IconButton { visible: bar.chapter; anchors.verticalCenter: parent.verticalCenter; opacity: bar.canUndo ? 1 : 0.45; enabled: bar.canUndo; icon: "M9 14 L4 9 L9 4 M4 9 L14 9 A6 6 0 0 1 14 21 L11 21"; tip: "Отменить · Ctrl+Z"; onClicked: bar.undoClicked() }
        IconButton { visible: bar.chapter; anchors.verticalCenter: parent.verticalCenter; opacity: bar.canRedo ? 1 : 0.45; enabled: bar.canRedo; icon: "M15 14 L20 9 L15 4 M20 9 L10 9 A6 6 0 0 0 10 21 L13 21"; tip: "Вернуть · Ctrl+Y"; onClicked: bar.redoClicked() }
    }

    // Шаги — посередине свободного места между левой и правой частью
    StepsBar {
        id: steps
        visible: bar.chapter
        x: Math.round(left.x + left.width + (right.x - (left.x + left.width) - width) / 2)
        anchors.verticalCenter: parent.verticalCenter
        current: bar.step
        available: [1, 2]
        // шаг 1 пройден, когда текст искали на всех страницах главы
        done: Chapter.isOpen && Chapter.pageCount > 0 && Chapter.newPages === 0 ? [1] : []
        onPicked: (s) => bar.stepPicked(s)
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
        Row {
            visible: bar.chapter
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 6; height: 6; radius: 3
                color: bar.saveState === "saved" ? Theme.ok : bar.saveState === "dirty" ? Theme.warn : Theme.acc
            }
            TText { text: bar.saveState === "saved" ? "Сохранено" : bar.saveState === "dirty" ? "Есть несохранённое" : "Сохраняю…"; size: 12; color: Theme.faint }
        }
        // «Релиз» — записать готовые файлы в «Готово»: новые и изменённые страницы (число — сколько страниц запишется)
        Row {
            visible: bar.chapter
            anchors.verticalCenter: parent.verticalCenter
            Rectangle {
                id: relBtn
                readonly property bool can: bar.releaseCount > 0 && !bar.busy
                width: relRow.implicitWidth + 24; height: 30
                color: relArea.containsMouse && can ? Theme.hover : Theme.raised
                opacity: can ? 1 : 0.55
                topLeftRadius: 8; bottomLeftRadius: 8
                Row { id: relRow; anchors.centerIn: parent; spacing: 8
                    Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.folder; size: 15 }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Релиз"; w: 600 }
                    Rectangle { visible: bar.releaseCount > 0; anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(18, relNum.implicitWidth + 10); height: 18; radius: 9; color: Theme.btn
                        TText { id: relNum; anchors.centerIn: parent; text: bar.releaseCount; size: 11; w: 700; color: "white" } } }
                TToolTip { visible: relArea.containsMouse; text: "Релиз — записать готовые файлы в «Готово»: новые и изменённые страницы" }
                MouseArea { id: relArea; anchors.fill: parent; hoverEnabled: true; enabled: relBtn.can; onClicked: bar.releaseClicked() }
            }
            Rectangle { width: 1; height: 30; color: Theme.line }
            // стрелка — меню: «Папка с готовыми», «Собрать zip» (форматы главы — подменю), «Форматы этой главы…»,
            // «Водяной знак…» (погашено, пока его нет)
            Rectangle {
                id: relMenuBtn
                width: 26; height: 30
                color: relMenuArea.containsMouse || relMenu.opened ? Theme.hover : Theme.raised
                topRightRadius: 8; bottomRightRadius: 8
                Icon { anchors.centerIn: parent; path: Icons.down; size: 13 }
                MouseArea { id: relMenuArea; anchors.fill: parent; hoverEnabled: true; onClicked: relMenu.opened ? relMenu.close() : relMenu.open() }
                TToolTip { visible: relMenuArea.containsMouse && !relMenu.opened; text: "Папка с готовыми, zip, форматы главы" }
                Popup {
                    id: relMenu
                    x: relMenuBtn.width - width; y: relMenuBtn.height + 10
                    width: 270
                    padding: 5
                    property var zip: []
                    onAboutToShow: { zip = Chapter.zipFormats(); zipSub.close() }
                    background: Rectangle { radius: 12; color: Theme.raised
                        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" } }
                    component MenuRow: Rectangle {
                        id: mr
                        property string icon
                        property string label
                        property bool can: true
                        property bool sub: false
                        property bool hot: false
                        signal picked()
                        width: 260; height: 30; radius: 6
                        color: (ma.containsMouse || hot) && can ? "#294d94ff" : "transparent"
                        opacity: can ? 1 : 0.45
                        Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; path: mr.icon; size: 15; color: Theme.dim }
                        TText { x: 35; anchors.verticalCenter: parent.verticalCenter; text: mr.label }
                        Icon { visible: mr.sub; anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter; path: "M9 6 L15 12 L9 18"; size: 13; color: Theme.faint }
                        MouseArea { id: ma; anchors.fill: parent; hoverEnabled: true; enabled: mr.can; onClicked: mr.picked() }
                    }
                    contentItem: Column {
                        MenuRow { icon: Icons.folder; label: "Папка с готовыми"; onPicked: { relMenu.close(); bar.readyFolderClicked() } }
                        MenuRow {
                            id: zipRow
                            icon: "M6 3 L18 3 L18 21 L6 21 Z M12 5 L12 6 M12 8 L12 9 M12 11 L12 12 M11 14 L13 14 L13 17 L11 17 Z"
                            label: "Собрать zip"
                            sub: relMenu.zip.length > 1
                            hot: zipSub.opened
                            onPicked: { if (relMenu.zip.length > 1) zipSub.open(); else { relMenu.close(); bar.zipClicked(relMenu.zip[0] || "png") } }
                            // форматы главы: какой собрать
                            Popup {
                                id: zipSub
                                x: -width - 10; y: -5
                                width: 160
                                padding: 5
                                background: Rectangle { radius: 12; color: Theme.raised
                                    RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" } }
                                contentItem: Column {
                                    Repeater {
                                        model: relMenu.zip
                                        Rectangle {
                                            required property string modelData
                                            width: 150; height: 30; radius: 6
                                            color: za.containsMouse ? "#294d94ff" : "transparent"
                                            TText { x: 12; anchors.verticalCenter: parent.verticalCenter; text: modelData === "psd" ? "PSD" : modelData === "webp" ? "WebP" : modelData.toUpperCase() }
                                            MouseArea { id: za; anchors.fill: parent; hoverEnabled: true; onClicked: { zipSub.close(); relMenu.close(); bar.zipClicked(modelData) } }
                                        }
                                    }
                                }
                            }
                        }
                        Item { width: 260; height: 9; Rectangle { x: 6; y: 4; width: parent.width - 12; height: 1; color: Theme.line } }
                        MenuRow { icon: Icons.dots; label: "Форматы этой главы…"; onPicked: { relMenu.close(); bar.formatsClicked() } }
                        MenuRow { icon: Icons.dots; label: "Водяной знак…"; can: false }
                    }
                }
            }
        }
        IconButton { id: settingsBtn; visible: bar.plainTitle.length === 0; anchors.verticalCenter: parent.verticalCenter; icon: Icons.settings; iconSize: 17; tip: "Настройки"; onClicked: bar.settingsClicked() }
        Row {
            visible: App.ownFrame   // с обычной рамкой Windows эти кнопки рисует она
            WinButton { id: minBtn; icon: Icons.minus; label: "Свернуть"; onClicked: bar.minimize ? bar.minimize() : bar.window.showMinimized() }
            WinButton {
                id: maxBtn
                icon: bar.maximized ? Icons.restore : Icons.max
                label: bar.maximized ? "Свернуть в окно" : "Развернуть"
                // На Windows кнопку ведёт система (меню раскладок Windows 11), программа только рисует её состояние.
                system: App.systemChrome
                systemHot: App.maxHovered && App.maxWindow === bar.window
                systemDown: App.maxPressed && App.maxWindow === bar.window
                onClicked: bar.maximized ? bar.window.showNormal() : bar.window.showMaximized()
            }
            WinButton { id: closeBtn; icon: Icons.close; label: "Закрыть"; danger: true; onClicked: bar.window.close() }
        }
    }

    Component.onCompleted: App.setTitleBarItems(bar.window, bar, maxBtn, [settingsBtn, minBtn, closeBtn, homeBtn, nameBtn, steps])
}
