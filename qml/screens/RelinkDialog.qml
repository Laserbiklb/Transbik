import QtQuick
import Transbik

// «Это «Глава 9 · Крыша»?» — в открываемой папке лежат страницы главы, у которой папка пропала.
TWindowDialog {
    id: root
    property string was
    property string now
    property int matched: 0
    property int total: 0
    property string thumb
    signal continueWith()
    signal asNew()
    property bool known: false   // true — эту самую папку уже открывали, главу убирали из списка
    dialogWidth: 580
    text: known ? "Эту папку ты уже открывал, потом глава ушла из списка недавних. Её работа сохранилась."
                : "Картинки в этой папке те же, что в главе, у которой папка пропала. Похоже, её перенесли или переименовали."

    function show(name, was, now, matched, total, thumb) {
        known = false
        title = "Это «" + name + "»?"
        root.was = was; root.now = now; root.matched = matched; root.total = total; root.thumb = thumb
        open()
    }
    function showKnown(name, folder, thumb) {
        known = true
        title = "Продолжить «" + name + "»?"
        root.now = folder; root.thumb = thumb
        open()
    }
    function pagesWord(n) {
        return n % 10 === 1 && n % 100 !== 11 ? "страницы" : "страниц"
    }
    Keys.onReturnPressed: { close(); continueWith() }
    Keys.onEnterPressed: { close(); continueWith() }

    Row {
        width: parent.width
        spacing: 16
        Rectangle {
            id: pic
            width: 90; height: 128; radius: 4
            color: Theme.paper
            clip: true
            Image { anchors.fill: parent; source: root.thumb; sourceSize: Qt.size(256, 256); asynchronous: true; fillMode: Image.PreserveAspectCrop; verticalAlignment: Image.AlignTop }
        }
        Column {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 106
            spacing: 8
            Row {
                visible: !root.known
                width: parent.width
                TText { id: wasLabel; text: "Было: "; color: Theme.faint }
                TText { width: parent.width - wasLabel.width; text: root.was; elide: Text.ElideMiddle }
            }
            Row {
                width: parent.width
                TText { id: nowLabel; text: root.known ? "Папка: " : "Сейчас: "; color: Theme.faint }
                TText { width: parent.width - nowLabel.width; text: root.now; elide: Text.ElideMiddle }
            }
            Row {
                visible: !root.known
                spacing: 6
                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.check; size: 14; stroke: 2.2; color: Theme.ok }
                TText {
                    color: Theme.ok
                    text: root.matched + " из " + root.total + " " + root.pagesWord(root.total) + " "
                          + (root.matched % 10 === 1 && root.matched % 100 !== 11 ? "совпадает" : "совпадают")
                }
            }
        }
    }
    TText {
        width: parent.width; wrapMode: Text.WordWrap
        size: 12; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight; color: Theme.faint
        text: root.known ? "«Начать заново» — глава откроется как новая, без прежней работы."
                         : "Если продолжить — перевод, чистка, правки и история отмены сохранятся."
    }

    buttons: [
        TButton { text: root.known ? "Начать заново" : "Нет, это новая глава"; onClicked: { root.close(); root.asNew() } },
        TButton { kind: "primary"; text: root.known ? "Продолжить" : "Продолжить с ней"; onClicked: { root.close(); root.continueWith() } }
    ]
}
