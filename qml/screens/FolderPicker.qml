import QtQuick
import QtQuick.Effects
import Transbik

// Своё окно выбора папки с главой (системное окно Windows не показывается).
FocusScope {
    id: root
    property string title: "Открыть папку с главой"
    property string selPath
    property string selName
    property int selPictures: 0
    signal chosen(string folder)
    anchors.fill: parent
    visible: false
    z: 90

    // Что откроется по кнопке: выбранная плитка, а без неё — сама открытая папка, если в ней есть картинки
    readonly property string target: selPath.length > 0 ? (selPictures > 0 ? selPath : "") : (fb.herePictures > 0 ? fb.path : "")

    FolderBrowser { id: fb; onPathChanged: root.clearSelection() }

    function open() {
        clearSelection()
        fb.start(App.setting("picker/folder", ""))
        visible = true
        grid.forceActiveFocus()
    }
    function close() { visible = false }
    function clearSelection() { selPath = ""; selName = ""; selPictures = 0; grid.currentIndex = -1 }
    function accept() {
        if (target.length === 0) return
        if (fb.path.length > 0) App.setSetting("picker/folder", fb.path)
        const t = target
        close()
        chosen(t)
    }
    Keys.onEscapePressed: close()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(1000, parent.width - 48)
        height: Math.min(640, parent.height - 48)
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }

        Item {
            id: head
            width: parent.width; height: 58
            TText { x: 16; anchors.verticalCenter: parent.verticalCenter; text: root.title; size: 16; w: 800 }
            IconButton { anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.close() }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.line }
        }

        // Назад, вперёд, строка пути, поиск, сортировка
        Row {
            id: bar
            x: 16; y: head.height + 10
            width: parent.width - 32
            spacing: 8
            IconButton { icon: Icons.back; iconSize: 15; tip: "Назад"; opacity: fb.canBack ? 1 : 0.4; onClicked: fb.back() }
            IconButton { icon: "M9 6 L15 12 L9 18"; iconSize: 15; tip: "Вперёд"; opacity: fb.canForward ? 1 : 0.4; onClicked: fb.forward() }
            Item {
                width: bar.width - 2 * 30 - 200 - 120 - 4 * 8; height: 32
                Rectangle { anchors.fill: parent; radius: Theme.radius; color: Theme.raised }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.IBeamCursor
                    onClicked: { pathEdit.text = fb.displayPath; pathEdit.bad = false; pathEdit.visible = true; pathEdit.forceActiveFocus(); pathEdit.selectAll() }
                }
                Row {
                    x: 10; height: parent.height
                    spacing: 6
                    visible: !pathEdit.visible
                    Repeater {
                        model: fb.crumbs
                        Row {
                            id: crumb
                            required property var modelData
                            required property int index
                            readonly property bool last: index === fb.crumbs.length - 1
                            height: parent.height
                            spacing: 6
                            TText { visible: crumb.index > 0; height: parent.height; verticalAlignment: Text.AlignVCenter; text: "›"; color: Theme.faint }
                            TText {
                                height: parent.height; verticalAlignment: Text.AlignVCenter
                                text: crumb.modelData.name
                                color: crumb.last || ca.containsMouse ? Theme.text : Theme.dim
                                MouseArea { id: ca; anchors.fill: parent; hoverEnabled: true; onClicked: if (crumb.modelData.path.length > 0) fb.open(crumb.modelData.path) }
                            }
                        }
                    }
                }
                TField {
                    id: pathEdit
                    anchors.fill: parent
                    visible: false
                    onAccepted: { if (fb.open(text)) { visible = false; grid.forceActiveFocus() } else bad = true }
                    onTextEdited: bad = false
                    onActiveFocusChanged: if (!activeFocus) visible = false
                    Keys.onEscapePressed: { visible = false; grid.forceActiveFocus() }
                }
            }
            TField { id: search; width: 200; placeholderText: "Поиск в папке"; onTextEdited: fb.filter = text; Connections { target: fb; function onFilterChanged() { if (fb.filter !== search.text) search.text = fb.filter } } }
            TSelect { width: 120; model: ["По имени", "По дате"]; currentIndex: fb.sort; onActivated: (i) => fb.sort = i }
        }

        // Быстрые папки и диски
        Column {
            id: side
            y: bar.y + 32 + 10
            width: 200
            topPadding: 6
            component Place: Item {
                id: pl
                property string label
                property string icon: Icons.folder
                property bool current: false
                property int indent: 13
                signal clicked()
                width: 200; height: 32
                Rectangle { anchors.fill: parent; color: pa.containsMouse ? Theme.raised : "transparent" }
                Rectangle { width: 3; height: parent.height; color: Theme.acc; visible: pl.current }
                Row {
                    x: pl.indent + 3; height: parent.height
                    spacing: 10
                    Icon { anchors.verticalCenter: parent.verticalCenter; path: pl.icon; size: 15; color: Theme.faint }
                    TText { anchors.verticalCenter: parent.verticalCenter; width: 150; elide: Text.ElideRight; text: pl.label; w: pl.current ? 700 : 500; color: pl.current ? Theme.text : Theme.dim }
                }
                MouseArea { id: pa; anchors.fill: parent; hoverEnabled: true; onClicked: pl.clicked() }
            }
            Repeater { model: fb.places; Place { required property var modelData; label: modelData.name; current: fb.path === modelData.path; onClicked: fb.open(modelData.path) } }
            Place { label: "Недавние главы"; current: fb.path.length === 0; onClicked: fb.openRecent() }
            Item { width: 200; height: 17; Rectangle { x: 12; y: 8; width: 176; height: 1; color: Theme.line } }
            Repeater { model: fb.drives; Place { required property var modelData; label: modelData.name; indent: 13; icon: "M3 14 L21 14 L21 19 L3 19 Z M5 14 L7 6 L17 6 L19 14 M17 16.5 L17.01 16.5"; current: fb.path === modelData.path; onClicked: fb.open(modelData.path) } }
        }
        Rectangle { x: 200; y: side.y; width: 1; height: foot.y - side.y; color: Theme.line }

        // Папки плитками
        GridView {
            id: grid
            x: 200 + 1 + 16 - 6; y: side.y + 12 - 6
            width: parent.width - x - 16 + 6
            height: foot.y - y
            clip: true
            focus: true
            cellWidth: Math.floor(width / 4)
            cellHeight: 142
            model: fb
            currentIndex: -1
            boundsBehavior: Flickable.StopAtBounds
            highlightFollowsCurrentItem: false
            onCurrentItemChanged: if (currentItem) currentItem.select()
            Keys.onReturnPressed: currentItem && currentItem.pictures === 0 ? fb.open(currentItem.path) : root.accept()
            Keys.onEnterPressed: currentItem && currentItem.pictures === 0 ? fb.open(currentItem.path) : root.accept()
            delegate: Item {
                id: tile
                required property int index
                required property string name
                required property string path
                required property int pictures
                required property string subtitle
                required property var thumbs
                readonly property bool sel: root.selPath === path
                function select() { root.selPath = path; root.selName = name; root.selPictures = pictures }
                width: grid.cellWidth; height: grid.cellHeight
                Rectangle {
                    anchors.fill: parent; anchors.margins: 6
                    radius: 10
                    color: tile.sel ? "#244d94ff" : ta.containsMouse ? Theme.hover : Theme.raised
                    border.width: tile.sel ? 1.5 : 0
                    border.color: Theme.acc
                    Item {
                        x: 10; y: 10; width: parent.width - 20; height: parent.height - 20 - 8 - 16 - 8 - 14
                        Row {
                            anchors.centerIn: parent
                            spacing: 3
                            visible: tile.thumbs.length > 0
                            Repeater {
                                model: tile.thumbs
                                Rectangle {
                                    required property string modelData
                                    width: 26; height: 38; radius: 2; color: Theme.paper; clip: true
                                    Image { anchors.fill: parent; source: parent.modelData; sourceSize: Qt.size(76, 76); asynchronous: true; fillMode: Image.PreserveAspectCrop }
                                }
                            }
                        }
                        Icon { anchors.centerIn: parent; visible: tile.thumbs.length === 0; path: Icons.folder; size: 34; stroke: 1.3; color: Theme.faint }
                    }
                    TText { x: 10; y: parent.height - 10 - 14 - 8 - 16; width: parent.width - 20; height: 16; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight; text: tile.name; size: 12; w: 600 }
                    TText { x: 10; y: parent.height - 10 - 14; width: parent.width - 20; horizontalAlignment: Text.AlignHCenter; text: tile.subtitle; size: 11; color: tile.pictures > 0 ? Theme.acc : Theme.faint }
                }
                MouseArea {
                    id: ta
                    anchors.fill: parent; anchors.margins: 6
                    hoverEnabled: true
                    onClicked: { grid.currentIndex = tile.index; tile.select(); grid.forceActiveFocus() }
                    onDoubleClicked: fb.open(tile.path)
                }
            }
            TText {
                anchors.centerIn: parent
                visible: grid.count === 0 && !fb.loading
                color: Theme.faint
                text: fb.filter.length > 0 ? "Ничего не найдено" : "Папок нет"
            }
        }

        Item {
            id: foot
            y: parent.height - height
            width: parent.width; height: 59
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Row {
                x: 16; anchors.verticalCenter: parent.verticalCenter
                visible: root.selPath.length > 0 || fb.herePictures > 0
                TText { text: "Выбрано: "; color: Theme.dim }
                TText { text: root.selPath.length > 0 ? root.selName : fb.hereName; w: 700 }
                TText { text: " · " + fb.picturesText(root.selPath.length > 0 ? root.selPictures : fb.herePictures); color: Theme.dim }
            }
            Row {
                anchors.right: parent.right; anchors.rightMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                TButton { text: "Отмена"; onClicked: root.close() }
                TButton { kind: "primary"; text: "Открыть главу"; on: root.target.length > 0; onClicked: root.accept() }
            }
        }
    }
}
