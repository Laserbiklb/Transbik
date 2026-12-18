import QtQuick
import QtQuick.Window
import Transbik

// Окно настроек. Всё сохраняется сразу, кнопки «Сохранить» нет.
// Разделы, чьих функций в программе ещё нет, видны, но погашены.
Window {
    id: win
    title: "Настройки"
    flags: App.ownFrame ? Qt.Window | Qt.FramelessWindowHint : Qt.Window
    width: 1440; height: 900
    minimumWidth: 960; minimumHeight: 600
    color: Theme.bg

    property string section: "save"
    readonly property var groups: [
        { name: "ГЛАВА", items: [
            { id: "save", text: "Сохранение", icon: Icons.check, words: "автосохранение сохранять минут ctrl+s шагов отмены история снимки вылет закрытие" },
            { id: "clean", text: "Чистка и вставка", icon: Icons.eraser, words: "простые пузыри чистить сразу заливка текст поверх рисунка qwen lama лама умная заливка звуки вставка перевода" },
            { id: "translate", text: "Перевод", icon: Icons.bubble, words: "chatgpt часть страниц задание инструкция проверка ошибок словарь languagetool орфография" },
            { id: "", text: "Улучшение картинок", icon: Icons.wand },
            { id: "output", text: "Готовые файлы", icon: Icons.folder, words: "формат png jpg webp psd качество предел веса оригинал слой папка готово" },
            { id: "", text: "Водяной знак", icon: Icons.stamp }] },
        { name: "ПРОГРАММА", items: [
            { id: "view", text: "Вид и окно", icon: Icons.eye, words: "рамка окно windows заголовок масштаб язык тема" },
            { id: "", text: "Мастерская", icon: Icons.brush },
            { id: "", text: "Клавиши", icon: Icons.keys },
            { id: "", text: "Уведомления", icon: Icons.msg }] },
        { name: "НЕЙРОСЕТИ И ДИСК", items: [
            { id: "comfy", text: "ComfyUI и Qwen", icon: Icons.gpu, words: "comfyui qwen модель лёгкий стандарт максимум скорость быстро обычно качество адрес workflow видеокарта nvidia" },
            { id: "", text: "Модели и ускорение", icon: Icons.layers },
            { id: "", text: "Место на диске", icon: Icons.folderTab }] }
    ]
    function matches(item) {
        const q = search.text.trim().toLowerCase()
        return q.length === 0 || item.text.toLowerCase().indexOf(q) >= 0 || (item.words || "").indexOf(q) >= 0
    }
    property Window mainWindow
    readonly property alias picker: picker
    // «Свернуть» у настроек — не на панель задач: окно прячется, а в главном окне внизу слева остаётся плашка
    // «Настройки»; щелчок по ней возвращает окно. (Windows сама свернула бы привязанное окно в полоску,
    // которую обрезает край экрана и по щелчку которой открывается системное меню.)
    property bool parked: false
    function park() { parked = true; hide() }
    onVisibleChanged: if (visible) parked = false
    onVisibilityChanged: (state) => { if (state === Window.Minimized) Qt.callLater(() => { win.showNormal(); win.park() }) } // свернули мимо своей кнопки
    // Размер, место и развёрнутость запоминаются, как у главного окна
    function openSection(id) {
        section = id
        if (!visible) App.placeWindow(win, "settingsWindow", 1440, 900, mainWindow)
        raise(); requestActivate()
    }
    Shortcut { sequences: ["Esc"]; enabled: !picker.visible; onActivated: win.close() }

    TitleBar { id: titleBar; window: win; width: parent.width; plainTitle: "Настройки"; minimize: () => win.park() }

    component NavItem: Item {
        id: nav
        property var item
        readonly property bool on: item.id !== "" && item.id === win.section
        readonly property bool can: item.id !== ""
        width: 240; height: 32
        opacity: can ? 1 : 0.45
        activeFocusOnTab: can
        Keys.onReturnPressed: if (can) win.section = item.id
        Accessible.role: Accessible.PageTab
        Accessible.name: item.text
        Rectangle { anchors.fill: parent; color: nav.can && (na.containsMouse || nav.activeFocus) && !nav.on ? "#262626" : "transparent" }
        Rectangle { width: 3; height: parent.height; color: Theme.acc; visible: nav.on }
        Icon { x: 16; anchors.verticalCenter: parent.verticalCenter; path: nav.item.icon; size: 15; color: nav.on ? Theme.acc : Theme.faint }
        TText { x: 41; anchors.verticalCenter: parent.verticalCenter; text: nav.item.text; w: nav.on ? 700 : 500; color: nav.on ? Theme.text : Theme.dim }
        MouseArea { id: na; anchors.fill: parent; hoverEnabled: true; onClicked: if (nav.can) win.section = nav.item.id }
        TToolTip { visible: na.containsMouse && !nav.can; text: "Появится вместе с этой частью программы" }
    }

    Rectangle {
        id: navCol
        anchors.top: titleBar.bottom; anchors.bottom: parent.bottom
        width: 240
        color: Theme.panel
        TField {
            id: search
            x: 12; y: 12; width: 216
            leftPadding: 33
            placeholderText: "Найти настройку"
            Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; path: Icons.search; size: 15; color: Theme.faint }
        }
        // Настройки открытой главы (макет ChapterLang): выбрана — синяя рамка; глава не открыта — погашено
        Rectangle {
            id: chapterBox
            x: 12; y: 58; width: 216; height: 68
            radius: 10
            readonly property bool on: win.section === "chapter"
            color: cba.containsMouse && Chapter.isOpen && !on ? Theme.hover : Theme.raised
            border.width: on ? 1.5 : 0
            border.color: Theme.acc
            opacity: Chapter.isOpen ? 1 : 0.45
            visible: search.text.trim().length === 0
            activeFocusOnTab: Chapter.isOpen
            Keys.onReturnPressed: if (Chapter.isOpen) win.section = "chapter"
            Accessible.role: Accessible.PageTab
            Accessible.name: "Открытая глава"
            TText { x: 12; y: 10; text: "ОТКРЫТАЯ ГЛАВА"; size: 11; w: 600; font.letterSpacing: 0.66; color: Theme.faint }
            TText { x: 12; y: 26; width: parent.width - 24; elide: Text.ElideRight; text: Chapter.isOpen ? Chapter.name : "Глава не открыта"; w: 600 }
            TText { x: 12; y: 44; text: "формат, язык, звуки, улучшение"; size: 12; color: Theme.faint }
            MouseArea { id: cba; anchors.fill: parent; hoverEnabled: true; cursorShape: Chapter.isOpen ? Qt.PointingHandCursor : Qt.ArrowCursor; onClicked: if (Chapter.isOpen) win.section = "chapter" }
        }
        // глава закрылась, пока открыты её настройки — к «Сохранению»
        Connections { target: Chapter; function onOpenChanged() { if (!Chapter.isOpen && win.section === "chapter") win.section = "save" } }
        // Список разделов прокручивается, если окно низкое: «Помощь» внизу всегда видна и ничем не перекрыта
        Flickable {
            y: chapterBox.visible ? 129 : 48
            width: parent.width
            height: parent.height - y - 56
            contentHeight: navList.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
        Column {
            id: navList
            spacing: 2
            Repeater {
                model: win.groups
                Column {
                    id: grp
                    required property var modelData
                    readonly property var shown: modelData.items.filter(win.matches)
                    visible: shown.length > 0
                    spacing: 2
                    TText { leftPadding: 16; topPadding: 14; bottomPadding: 6; text: grp.modelData.name; size: 11; w: 600; font.letterSpacing: 0.66; color: Theme.faint }
                    Repeater { model: grp.shown; NavItem { required property var modelData; item: modelData } }
                }
            }
            TText {
                visible: search.text.trim().length > 0 && win.groups.every(g => g.items.filter(win.matches).length === 0)
                leftPadding: 16; topPadding: 14; text: "Ничего не найдено"; color: Theme.faint
            }
        }
        }
        NavItem { anchors.bottom: parent.bottom; anchors.bottomMargin: 12; item: ({ id: "", text: "Помощь", icon: Icons.help }) }
    }

    Flickable {
        anchors.left: navCol.right; anchors.right: parent.right
        anchors.top: titleBar.bottom; anchors.bottom: parent.bottom
        contentHeight: content.height + 56
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: content
            x: 36; y: 28
            width: parent.width - 72
            spacing: 16
            Column {
                spacing: 6
                TText { text: pageLoader.item ? pageLoader.item.title : ""; size: 22; w: 800 }
                TText { text: pageLoader.item ? pageLoader.item.sub : ""; color: Theme.dim }
            }
            Loader {
                id: pageLoader
                width: parent.width
                source: win.section === "view" ? "SetView.qml" : win.section === "translate" ? "SetTranslate.qml" : win.section === "clean" ? "SetClean.qml" : win.section === "comfy" ? "SetComfy.qml" : win.section === "output" ? "SetOutput.qml" : win.section === "chapter" && Chapter.isOpen ? "SetChapter.qml" : "SetSave.qml"
                onLoaded: if (item.hasOwnProperty("picker")) item.picker = picker
            }
        }
    }

    // Своё окно выбора папки или файла (разделу «ComfyUI и Qwen»)
    FolderPicker { id: picker }
}
