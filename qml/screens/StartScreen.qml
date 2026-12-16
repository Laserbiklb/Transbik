import QtQuick
import Transbik

// Стартовый экран: недавние главы (до 8, последняя открытая наверху) или крупная подсказка, если список пуст.
Item {
    id: root
    property bool dragging: false     // над окном держат папку или картинку
    signal pickFolder()
    signal backToChapter()
    signal relink(int row, string name)
    signal openFailed(string message)
    signal removed(string name)

    // ---- Пусто ----
    Column {
        visible: Recent.count === 0
        anchors.centerIn: parent
        width: Math.min(640, parent.width * 0.9)
        spacing: 18
        DashedRect {
            width: parent.width; height: 300
            radius: 16; lineWidth: 2
            active: root.dragging
            Column {
                anchors.centerIn: parent
                spacing: 14
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 64; height: 64; radius: 16; color: Theme.raised
                    Icon { anchors.centerIn: parent; path: Icons.folder; size: 30; color: Theme.acc }
                }
                TText { anchors.horizontalCenter: parent.horizontalCenter; text: "Перетащи сюда папку с главой"; size: 22; w: 800 }
                TText { anchors.horizontalCenter: parent.horizontalCenter; text: "или любую картинку из неё"; size: 14; color: Theme.dim }
                TButton { anchors.horizontalCenter: parent.horizontalCenter; kind: "primary"; icon: Icons.folder; text: "Выбрать папку…"; onClicked: root.pickFolder() }
            }
        }
        TText {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            lineHeight: 1.6 * 13; lineHeightMode: Text.FixedHeight
            color: Theme.faint
            text: "Глава — это папка с картинками страниц: JPG, PNG, WebP, AVIF, BMP, а также гифки, анимированные WebP и APNG, короткие MP4.\nЗдесь будут недавние главы, чтобы продолжать с того же места."
        }
    }

    // ---- Недавние главы ----
    Flickable {
        visible: Recent.count > 0
        anchors.fill: parent
        contentHeight: content.height + 72
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        Column {
            id: content
            width: Math.min(1180, root.width) - 80
            x: (root.width - width) / 2
            y: 36
            spacing: 22
            Item {
                width: parent.width; height: 53
                TText { text: "Недавние главы"; size: 26; w: 800 }
                TText { y: 37; text: "Щёлкни по главе — она откроется там, где ты остановился."; color: Theme.dim }
                Row {
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    spacing: 10
                    TButton { visible: Chapter.isOpen; anchors.verticalCenter: parent.verticalCenter; icon: Icons.back; text: "Вернуться к открытой главе"; onClicked: root.backToChapter() }
                    TButton { kind: "primary"; icon: Icons.folder; text: "Открыть папку с главой…"; onClicked: root.pickFolder() }
                }
            }
            Grid {
                id: grid
                width: parent.width
                columns: Math.max(1, Math.floor((width + 18) / (220 + 18)))
                spacing: 18
                Repeater {
                    model: Recent
                    ChapterCard {
                        width: (grid.width - (grid.columns - 1) * 18) / grid.columns
                        onOpenRequested: { const e = Recent.openAt(index); if (e.length > 0) root.openFailed(e) }
                        onRemoveRequested: root.removed(Recent.remove(index))
                        onRelinkRequested: root.relink(index, name)
                    }
                }
            }
            DashedRect {
                width: parent.width; height: 88
                active: root.dragging
                Row {
                    anchors.centerIn: parent
                    spacing: 12
                    Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.folder; size: 20; color: Theme.faint }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Перетащи сюда папку с главой или любую картинку из неё"; size: 14; w: 500; color: Theme.faint }
                }
            }
        }
    }
}
