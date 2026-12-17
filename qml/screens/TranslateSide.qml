import QtQuick
import Transbik

// Шаг «Перевод», справа: фразы открытой страницы — номер, тип, оригинал и поле перевода.
// «Все / Без перевода». Строка «ошибок в главе: N» открывает список ошибок; подсказка про подчёркнутые слова.
Item {
    id: root
    readonly property var list: Chapter.pagePhrases
    property bool active: false
    signal openErrors()                                         // «ошибок в главе: N · список ›»
    signal spellMenu(int n, var err, real sx, real sy)          // правая кнопка по слову с ошибкой
    readonly property bool hasErrors: Chapter.spellOn && Chapter.spellCount > 0
    // Tab / Shift+Tab из поля: к соседней фразе страницы, которой нужен перевод; у края списка фокус остаётся
    function step(i, forward) {
        for (let j = i + (forward ? 1 : -1); j >= 0 && j < list.count; j += forward ? 1 : -1) {
            if (!root.list.get(j).needs) continue
            list.positionViewAtIndex(j, ListView.Contain)
            const it = list.itemAtIndex(j)
            if (it) it.field.focusField()
            return
        }
    }

    Item {
        id: head
        width: parent.width; height: 40
        TText { x: 14; height: 40; verticalAlignment: Text.AlignVCenter; w: 600; textFormat: Text.StyledText
            text: "Фразы страницы <font color='" + Theme.faint + "'>" + root.list.total + "</font>" }
        Segmented {
            anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
            itemHeight: 24
            items: [{ text: "Все " + root.list.total, value: false }, { text: "Без перевода " + root.list.missing, value: true }]
            value: root.list.missingOnly
            onPicked: (v) => root.list.missingOnly = v
        }
    }
    // «ошибок в главе: N» — только когда ошибки есть
    Rectangle {
        id: errors
        visible: root.hasErrors
        x: 14; y: 40; width: parent.width - 28; height: visible ? 30 : 0
        radius: 8; color: errArea.containsMouse ? "#2af2555a" : "#1af2555a"
        Row {
            x: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.warn; size: 13; stroke: 2; color: Theme.err }
            TText { anchors.verticalCenter: parent.verticalCenter; text: "ошибок в главе: " + Chapter.spellCount; size: 12; w: 600; color: Theme.err }
        }
        TText { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; text: "список ›"; size: 12; w: 500; color: Theme.faint }
        MouseArea { id: errArea; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: root.openErrors() }
    }

    ListView {
        id: list
        y: errors.visible ? errors.y + errors.height + 6 : 40
        width: parent.width
        height: Math.min(contentHeight, root.height - y - note.height - 16)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.list
        currentIndex: root.list.indexOf(Chapter.selected)
        onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Item {
            id: row
            required property int index
            required property int n
            required property string kind
            required property string text
            required property string ru
            required property bool needs
            required property var errors
            required property bool working
            property alias field: fld
            readonly property bool sel: Chapter.selected === n
            width: list.width
            height: col.implicitHeight + 20
            Rectangle { width: 3; height: parent.height; color: row.sel ? Theme.acc : "transparent" }
            TText { x: 14; y: 10; width: 20; text: row.n; size: 12; w: 600; color: row.sel ? Theme.text : Theme.faint; lineHeight: 18; lineHeightMode: Text.FixedHeight }
            Column {
                id: col
                x: 44; y: 10; width: parent.width - 44 - 14
                spacing: 6
                Row {
                    width: parent.width; spacing: 6; height: 16
                    Icon { anchors.verticalCenter: parent.verticalCenter; path: row.kind === "sfx" ? Icons.boom : row.kind === "skip" ? Icons.skip : Icons.bubble; size: 13; color: Theme.faint }
                    TText {
                        id: enText
                        anchors.verticalCenter: parent.verticalCenter; width: parent.width - 19; text: row.text; size: 12; color: Theme.faint; elide: Text.ElideRight
                        // «Найти и заменить» в оригинале — найденное подсвечено
                        Rectangle {
                            readonly property var mark: Chapter.findMark
                            visible: mark.n === row.n && mark.original === true
                            z: -1; radius: 3; color: "#59f0b429"
                            x: visible ? enFm.advanceWidth(row.text.substring(0, mark.o)) - 2 : 0
                            width: visible ? Math.min(enFm.advanceWidth(row.text.substr(mark.o, mark.l)) + 4, enText.width - x) : 0
                            y: (enText.height - height) / 2; height: enFm.height
                        }
                        FontMetrics { id: enFm; font: enText.font }
                    }
                }
                TranslationField { id: fld; width: parent.width; n: row.n; ru: row.ru; kind: row.kind; needs: row.needs; selected: row.sel
                    errors: row.errors; working: row.working
                    onTabbed: (forward) => root.step(row.index, forward)
                    onSpellMenu: (err, sx, sy) => root.spellMenu(row.n, err, sx, sy) }
            }
            MouseArea { anchors.fill: parent; z: -1; onClicked: Chapter.selected = row.n }
        }
    }
    // на странице нет фраз или все переведены (при «Без перевода»)
    TText {
        visible: list.count === 0
        x: 14; y: list.y + 4; width: parent.width - 28
        wrapMode: Text.WordWrap; color: Theme.dim; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
        text: root.list.total === 0 ? "На этой странице текст не найден." : "На этой странице всё переведено."
    }
    // «перевод съехал» после вставки, иначе — подсказка про ошибки (когда они есть)
    Rectangle {
        id: note
        visible: Chapter.shiftNote.length > 0 || root.hasErrors || Chapter.method === "model"
        x: 14; y: list.count === 0 ? list.y + 40 : list.y + list.height + (Chapter.shiftNote.length > 0 ? 10 : 8)
        width: parent.width - 28; height: visible ? noteText.implicitHeight + 20 : 0
        radius: 8; color: Theme.raised
        TText { id: noteText; x: 12; y: 10; width: parent.width - 24; size: 12; color: Theme.dim; wrapMode: Text.WordWrap
            lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
            text: Chapter.shiftNote.length > 0 ? Chapter.shiftNote
                : Chapter.method === "model" ? "Когда части готовы — совет: проверь фразы. Перед «Старт» программа сама выгрузит модель из LM Studio, чтобы памяти видеокарты хватило для Qwen."
                : "Правая кнопка по подчёркнутому слову — варианты исправления и «Пропустить везде»." }
    }

    // Фразу выбрали на странице — её поле перевода получает фокус (сразу печатать)
    Connections {
        target: Chapter
        enabled: root.active
        function onSelectedChanged() {
            const i = root.list.indexOf(Chapter.selected)
            if (i < 0) return
            list.positionViewAtIndex(i, ListView.Contain)
            const it = list.itemAtIndex(i)
            if (it && !it.field.editing) it.field.focusField()
        }
    }
}
