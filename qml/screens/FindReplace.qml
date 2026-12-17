import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import Transbik

// «Найти и заменить» (Ctrl+H): по переводу (или оригиналу — только искать) всей главы или открытой страницы.
// «Найти далее» открывает страницу фразы и подсвечивает найденное; «Заменить всё» — один шаг отмены.
// Ширина 380, отступ 14, скругление 12 — как в макете FindReplace.
Popup {
    id: root
    width: 380
    padding: 14
    closePolicy: Popup.CloseOnEscape
    background: Rectangle {
        radius: 12; color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" }
    }

    property bool original: false     // в оригинале — только искать
    property bool pageOnly: false
    property bool matchCase: false
    property bool wholeWord: false
    property var matches: []
    property alias findText: findField.text           // для проверок
    property alias replaceText: replaceField.text
    property int current: -1          // показанное совпадение
    readonly property bool canReplace: !original && matches.length > 0 && !Chapter.busy

    function refresh() {
        matches = Chapter.findMatches(findField.text, original, pageOnly, matchCase, wholeWord)
        if (current >= matches.length) current = -1
    }
    function same(a, b) { return a && b && a.n === b.n && a.o === b.o && a.l === b.l }
    // показать совпадение: страница фразы, выбор, подсветка, строка внизу
    function show(i) {
        current = i
        const m = matches[i]
        if (Chapter.page !== m.page - 1) Chapter.page = m.page - 1
        Chapter.selected = m.n
        Chapter.findMark = { n: m.n, o: m.o, l: m.l, original: original }
        // выбор фразы отдаёт фокус её полю справа — возвращаем: Enter снова «Найти далее», Esc закрывает окно
        if (!replaceField.activeFocus) findField.forceActiveFocus()
        Chapter.showMessage("Найдено " + matches.length + (original ? " в оригинале " : " в переводе ") + (pageOnly ? "страницы" : "главы")
                            + " · показана " + (i + 1) + "-я: № " + m.n + ", стр. " + m.page)
    }
    function findNext(dir) {
        refresh()
        if (matches.length === 0) { Chapter.findMark = ({}); Chapter.showMessage(findField.text.length > 0 ? "Ничего не найдено" : ""); return }
        if (current < 0) {
            // первый раз — с открытой страницы
            let i = matches.findIndex(m => m.page - 1 >= Chapter.page)
            if (dir < 0) { i = (i < 0 ? matches.length : i) - 1; if (i < 0) i = matches.length - 1 }
            show(i < 0 ? 0 : i)
        } else {
            show((current + dir + matches.length) % matches.length)
        }
    }
    function replaceOne() {
        refresh()
        if (!canReplace) return
        const shown = Chapter.findMark
        const i = matches.findIndex(m => same(m, shown))
        if (i < 0) { findNext(1); return }          // ещё ничего не показано — сначала показать
        const m = matches[i]
        Chapter.replaceMatches([m], replaceField.text, findField.text)
        refresh()
        // дальше — следующее по порядку: совпадения идут по порядку чтения, заменённое ушло со своего места;
        // совпадения внутри только что вставленного текста пропускаются
        const after = m.o + replaceField.text.length
        let j = i
        while (j < matches.length && matches[j].n === m.n && matches[j].o < after) ++j
        if (matches.length === 0) { current = -1; Chapter.findMark = ({}); Chapter.showMessage("Заменено. Больше не найдено"); return }
        show(j < matches.length ? j : 0)
    }
    function replaceAll() {
        refresh()
        if (!canReplace) return
        const k = Chapter.replaceMatches(matches, replaceField.text, findField.text)
        current = -1
        Chapter.findMark = ({})
        refresh()
        Chapter.showMessage("Заменено " + k + ": «" + findField.text + "» → «" + replaceField.text + "»")
    }
    onOpened: { findField.forceActiveFocus(); findField.selectAll(); refresh() }
    onClosed: { Chapter.findMark = ({}); current = -1 }
    Connections {
        target: Chapter
        enabled: root.opened
        function onPhrasesChanged() { root.refresh() }
        function onPageChanged() { if (root.pageOnly) { root.current = -1; root.refresh() } }
    }

    contentItem: Column {
        spacing: 10
        Item {
            width: parent.width; height: 30
            Row {
                anchors.verticalCenter: parent.verticalCenter; spacing: 6
                TText { anchors.baseline: parent.children[1].baseline; text: "Найти и заменить"; size: 14; w: 700 }
                TText { text: "Ctrl+H"; size: 12; w: 500; color: Theme.faint }
            }
            IconButton { anchors.right: parent.right; icon: Icons.close; onClicked: root.close() }
        }
        Row {
            width: parent.width; spacing: 8
            TField {
                id: findField
                width: parent.width - (count.visible ? count.implicitWidth + 8 : 0)
                onTextChanged: { root.current = -1; root.refresh(); Chapter.findMark = ({}) }
                Keys.onReturnPressed: (e) => root.findNext((e.modifiers & Qt.ShiftModifier) ? -1 : 1)
                Keys.onEnterPressed: (e) => root.findNext((e.modifiers & Qt.ShiftModifier) ? -1 : 1)
            }
            TText {
                id: count
                anchors.verticalCenter: parent.verticalCenter
                visible: findField.text.length > 0
                size: 12; w: 600; color: Theme.dim
                text: root.matches.length === 0 ? "нет" : root.current >= 0 ? (root.current + 1) + " из " + root.matches.length : "" + root.matches.length
            }
        }
        TField {
            id: replaceField
            width: parent.width
            enabled: !root.original
            opacity: root.original ? 0.45 : 1
            Keys.onReturnPressed: root.replaceOne()
            Keys.onEnterPressed: root.replaceOne()
        }
        Flow {
            width: parent.width; spacing: 8
            Segmented {
                itemHeight: 24
                items: [{ text: "В переводе", value: false }, { text: "В оригинале", value: true }]
                value: root.original
                onPicked: (v) => { root.original = v; root.current = -1; Chapter.findMark = ({}); root.refresh() }
            }
            Segmented {
                itemHeight: 24
                items: [{ text: "Вся глава", value: false }, { text: "Эта страница", value: true }]
                value: root.pageOnly
                onPicked: (v) => { root.pageOnly = v; root.current = -1; Chapter.findMark = ({}); root.refresh() }
            }
        }
        Row {
            spacing: 16
            TCheck { text: "Учитывать регистр"; checked: root.matchCase; onToggled: (on) => { root.matchCase = on; root.current = -1; root.refresh() } }
            TCheck { text: "Целое слово"; checked: root.wholeWord; onToggled: (on) => { root.wholeWord = on; root.current = -1; root.refresh() } }
        }
        Flow {
            width: parent.width; spacing: 8
            TButton { text: "Найти далее"; on: root.matches.length > 0; onClicked: root.findNext(1) }
            TButton { text: "Заменить"; on: root.canReplace; onClicked: root.replaceOne() }
            TButton { kind: "primary"; text: "Заменить всё"; on: root.canReplace; onClicked: root.replaceAll() }
        }
        TText {
            width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
            lineHeight: 18; lineHeightMode: Text.FixedHeight
            text: "«Найти далее» переходит к фразе на её странице. «Заменить всё» — один шаг отмены. В оригинале можно только искать, без замены."
        }
    }
}
