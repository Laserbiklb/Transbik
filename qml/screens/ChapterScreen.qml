import QtQuick
import Transbik

// Экран главы: страницы слева, страница посередине, справа — фразы страницы.
Item {
    id: root
    property alias view: page
    property bool panelsHidden: false   // Tab: спрятать все панели, видна только страница

    // ---- Страницы слева: миниатюры ----
    Rectangle {
        id: rail
        visible: !root.panelsHidden
        width: 108; height: parent.height
        color: Theme.panel
        TText { x: 12; height: 40; verticalAlignment: Text.AlignVCenter; text: "Страницы"; size: 12; w: 600; color: Theme.dim }
        TText { anchors.right: parent.right; anchors.rightMargin: 12; height: 40; verticalAlignment: Text.AlignVCenter; text: Chapter.pageCount; size: 12; w: 600; color: Theme.faint }
        ListView {
            id: thumbs
            y: 40; width: parent.width; height: parent.height - 40
            topMargin: 4; bottomMargin: 12
            spacing: 12
            clip: true
            model: Chapter
            currentIndex: Chapter.page
            boundsBehavior: Flickable.StopAtBounds
            highlightFollowsCurrentItem: false
            onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
            delegate: Item {
                id: th
                required property int index
                required property int number
                required property string thumb
                readonly property bool cur: index === Chapter.page
                width: thumbs.width; height: 108 + 6 + 13
                Rectangle {
                    x: 16 - 4; y: -4; width: 84; height: 116; radius: 7
                    color: "transparent"; border.width: 2; border.color: Theme.acc
                    visible: th.cur
                }
                Rectangle {
                    id: frame
                    x: 16; width: 76; height: 108; radius: 4
                    color: Theme.paper
                    clip: true
                    Image { anchors.fill: parent; source: th.thumb; sourceSize: Qt.size(216, 216); asynchronous: true; fillMode: Image.PreserveAspectCrop; verticalAlignment: Image.AlignTop }
                }
                TText { y: 114; width: parent.width; horizontalAlignment: Text.AlignHCenter; text: th.number; size: 11; w: th.cur ? 700 : 500; color: th.cur ? Theme.text : Theme.faint }
                MouseArea { anchors.fill: frame; onClicked: Chapter.page = th.index }
            }
        }
    }

    // ---- Страница посередине ----
    Rectangle {
        id: center
        x: root.panelsHidden ? 0 : rail.width + 1
        width: root.panelsHidden ? parent.width : parent.width - rail.width - side.width - 2
        height: parent.height
        color: Theme.deep

        // Просмотр страницы ставится ровно на точки экрана (иначе при масштабе Windows 125% картинка мылится)
        PixelSnap {
            id: snap
            anchors.fill: parent
            PageView {
                id: page
                x: snap.childX; y: snap.childY
                width: snap.childWidth; height: snap.childHeight   // в точках экрана
                transform: Scale { xScale: snap.xScale; yScale: snap.yScale }
                source: Chapter.pagePath
                // Новая страница мягко проявляется
                onPageLoaded: appear.restart()
                NumberAnimation { id: appear; target: page; property: "opacity"; from: 0.4; to: 1; duration: Theme.motion; easing.type: Easing.OutCubic }
            }
        }

        // Кнопки шага «Найти текст» (сам поиск — на этапе «Основной путь»)
        Row {
            visible: !root.panelsHidden
            x: 16; y: 14
            spacing: 8
            TButton { kind: "primary"; icon: Icons.play; text: "Найти текст"; on: false }
            Pill {
                PillButton { icon: Icons.redo; text: "Искать заново"; on: false }
                PillButton { icon: Icons.plus; text: "Добавить фразу"; on: false }
                PillButton { icon: Icons.down; iconSize: 12; text: "Звуки: переводить"; on: false }
                Item {
                    width: lang.implicitWidth + 25; height: 28
                    Rectangle { width: 1; height: 28; color: Theme.line }
                    TText { id: lang; x: 13; height: 28; verticalAlignment: Text.AlignVCenter; text: "Язык определится при поиске"; size: 12; color: Theme.faint }
                }
            }
        }

        TText {
            x: 16; anchors.bottom: parent.bottom; anchors.bottomMargin: 14
            size: 12; w: 500; color: Theme.faint
            text: "Стр. " + (Chapter.page + 1) + " из " + Chapter.pageCount + (page.pageSize.width > 0 ? " · " + page.pageSize.width + " × " + page.pageSize.height : "")
        }

        // Масштаб
        Pill {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 14
            IconButton { size: 28; icon: Icons.minus; iconSize: 14; tip: "Отдалить"; onClicked: page.zoomOut() }
            Item {
                width: 48; height: 28
                TText { anchors.centerIn: parent; visible: !zoomEdit.visible; text: page.zoomPercent + "%"; size: 12; w: 600 }
                MouseArea { anchors.fill: parent; cursorShape: Qt.IBeamCursor; onClicked: { zoomEdit.text = page.zoomPercent; zoomEdit.visible = true; zoomEdit.forceActiveFocus(); zoomEdit.selectAll() } }
                TField {
                    id: zoomEdit
                    anchors.fill: parent; anchors.topMargin: 1; anchors.bottomMargin: 1
                    visible: false
                    leftPadding: 2; rightPadding: 2
                    horizontalAlignment: TextInput.AlignHCenter
                    font.pixelSize: 12
                    validator: IntValidator { bottom: 2; top: 3200 }
                    onAccepted: { page.setZoomPercent(Number(text)); visible = false }
                    onActiveFocusChanged: if (!activeFocus) visible = false
                    Keys.onEscapePressed: visible = false
                }
            }
            IconButton { size: 28; icon: Icons.plus; iconSize: 14; tip: "Приблизить"; onClicked: page.zoomIn() }
            Item { width: 9; height: 28; Rectangle { x: 4; y: 6; width: 1; height: 16; color: Theme.line } }
            PillButton { text: "Целиком"; active: page.fitMode; tip: "Вся страница в окне"; onClicked: page.fit() }
            PillButton { text: "100%"; active: !page.fitMode && page.zoomPercent === 100; tip: "Настоящий размер, точка в точку"; onClicked: page.actualSize() }
        }
    }

    // ---- Справа: фразы страницы ----
    Rectangle {
        id: side
        visible: !root.panelsHidden
        anchors.right: parent.right
        width: Math.min(380, Math.max(340, parent.width - 108 - 960))
        height: parent.height
        color: Theme.panel
        TText { x: 14; height: 40; verticalAlignment: Text.AlignVCenter; text: "Фразы страницы"; w: 600 }
        Column {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: 20
            width: parent.width - 56
            spacing: 12
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 52; height: 52; radius: 14; color: Theme.raised
                Icon { anchors.centerIn: parent; path: Icons.bubble; size: 24 }
            }
            TText { width: parent.width; horizontalAlignment: Text.AlignHCenter; text: "Текст ещё не искали"; size: 15; w: 700 }
            TText {
                width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight; color: Theme.dim
                text: "«Найти текст» найдёт пузыри и надписи на всех " + Chapter.pageCount + " страницах и пронумерует фразы по порядку чтения — сквозь всю главу."
            }
            TText {
                width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                size: 12; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight; color: Theme.faint
                text: "Язык оригинала программа узнаёт сама и покажет над страницей. Поменять его, если ошиблась, — в настройках главы."
            }
        }
    }

    // ↑ ↓ и Page Up / Page Down — предыдущая и следующая страница; Ctrl+S — сохранить сейчас
    Shortcut { sequences: ["Up", "PgUp"]; enabled: root.visible; onActivated: Chapter.page = Chapter.page - 1 }
    Shortcut { sequences: ["Down", "PgDown"]; enabled: root.visible; onActivated: Chapter.page = Chapter.page + 1 }
    Shortcut { sequences: [StandardKey.Save]; enabled: root.visible; onActivated: Chapter.save() }
}
