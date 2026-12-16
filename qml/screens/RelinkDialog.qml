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
    dialogWidth: 580
    text: "Картинки в этой папке те же, что в главе, у которой папка пропала. Похоже, её перенесли или переименовали."

    function show(name, was, now, matched, total, thumb) {
        title = "Это «" + name + "»?"
        root.was = was; root.now = now; root.matched = matched; root.total = total; root.thumb = thumb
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
                width: parent.width
                TText { id: wasLabel; text: "Было: "; color: Theme.faint }
                TText { width: parent.width - wasLabel.width; text: root.was; elide: Text.ElideMiddle }
            }
            Row {
                width: parent.width
                TText { id: nowLabel; text: "Сейчас: "; color: Theme.faint }
                TText { width: parent.width - nowLabel.width; text: root.now; elide: Text.ElideMiddle }
            }
            Row {
                spacing: 6
                Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.check; size: 14; stroke: 2.2; color: root.matched === root.total ? Theme.ok : Theme.warn }
                TText {
                    color: root.matched === root.total ? Theme.ok : Theme.warn
                    text: root.matched + " из " + root.total + " " + root.pagesWord(root.total) + " "
                          + (root.matched % 10 === 1 && root.matched % 100 !== 11 ? "совпадает" : "совпадают")
                }
            }
        }
    }
    TText {
        width: parent.width; wrapMode: Text.WordWrap
        size: 12; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight; color: Theme.faint
        text: "Если продолжить — перевод, чистка, правки и история отмены сохранятся."
    }

    buttons: [
        TButton { text: "Нет, это новая глава"; onClicked: { root.close(); root.asNew() } },
        TButton { kind: "primary"; text: "Продолжить с ней"; onClicked: { root.close(); root.continueWith() } }
    ]
}
