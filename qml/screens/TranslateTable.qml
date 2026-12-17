import QtQuick
import Transbik

// Шаг «Перевод»: таблица всех фраз главы — номер, страница, тип, оригинал и перевод рядом, правка прямо в строке.
// Двойной щелчок по строке — открыть её страницу. «Найти фразу» — по номеру, оригиналу или переводу.
Rectangle {
    id: root
    color: Theme.bg
    readonly property var list: Chapter.allPhrases
    signal back()                       // «К странице N» и двойной щелчок
    signal openErrors()                 // «ошибок: N»
    signal spellMenu(int n, var err, real sx, real sy)   // правая кнопка по слову с ошибкой
    property string query: ""
    readonly property var cols: [52, 52, 110]
    readonly property real restW: grid.width - 3 - cols[0] - cols[1] - cols[2]
    readonly property real enW: restW / 2.15
    readonly property real ruW: restW - enW

    // Tab / Shift+Tab из поля: к соседней видимой фразе, которой нужен перевод; у края таблицы фокус остаётся
    function step(i, forward) {
        for (let j = i + (forward ? 1 : -1); j >= 0 && j < body.count; j += forward ? 1 : -1) {
            const p = root.list.get(j)
            if (!p.needs || !root.match(p)) continue
            body.positionViewAtIndex(j, ListView.Contain)
            const it = body.itemAtIndex(j)
            if (it) it.field.focusField()
            return
        }
    }
    function match(r) {
        const q = query.trim().toLowerCase()
        return q.length === 0 || String(r.n) === q || r.text.toLowerCase().indexOf(q) >= 0 || r.ru.toLowerCase().indexOf(q) >= 0
    }

    Item {
        id: top
        x: 16; width: parent.width - 32; height: 56
        TButton { id: backBtn; anchors.verticalCenter: parent.verticalCenter; icon: Icons.back; text: "К странице " + (Chapter.page + 1); onClicked: root.back() }
        TText { anchors.left: backBtn.right; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter; text: "Все фразы главы"; size: 15; w: 700 }
        Row {
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
            spacing: 12
            Segmented {
                anchors.verticalCenter: parent.verticalCenter
                itemHeight: 24
                items: [{ text: "Все " + root.list.total, value: false }, { text: "Без перевода " + root.list.missing, value: true }]
                value: root.list.missingOnly
                onPicked: (v) => root.list.missingOnly = v
            }
            // «ошибок: N» — только когда ошибки есть; по щелчку — список ошибок главы
            Rectangle {
                id: errBtn
                visible: Chapter.spellOn && Chapter.spellCount > 0
                anchors.verticalCenter: parent.verticalCenter
                width: errRow.implicitWidth + 20; height: 30; radius: 8; color: errArea.containsMouse ? "#2af2555a" : "#1af2555a"
                Row { id: errRow; x: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                    Icon { anchors.verticalCenter: parent.verticalCenter; path: Icons.warn; size: 13; stroke: 2; color: Theme.err }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "ошибок: " + Chapter.spellCount; size: 12; w: 600; color: Theme.err } }
                MouseArea { id: errArea; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: root.openErrors() }
            }
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 220; height: 30; radius: 8; color: Theme.raised
                border.width: search.activeFocus ? 1.5 : 0; border.color: Theme.acc
                Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; path: Icons.find; size: 14; color: Theme.faint }
                TextInput {
                    id: search
                    x: 32; width: parent.width - 42; anchors.verticalCenter: parent.verticalCenter
                    font.family: Theme.font; font.pixelSize: 13; color: Theme.text
                    selectionColor: "#734d94ff"; selectedTextColor: Theme.text; selectByMouse: true; clip: true
                    onTextChanged: root.query = text
                    Keys.onEscapePressed: { text = ""; focus = false }
                    TText { visible: search.text.length === 0; text: "Найти фразу"; color: Theme.faint }
                }
            }
        }
    }

    Rectangle {
        id: grid
        x: 16; y: top.height; width: parent.width - 32
        height: Math.min(34 + body.contentHeight, parent.height - y - hint.height)
        radius: 10; color: Theme.panel
        clip: true
        Row {
            id: headRow
            height: 34
            TText { width: root.cols[0] + 3; leftPadding: 16; height: 34; verticalAlignment: Text.AlignVCenter; text: "№"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
            TText { width: root.cols[1]; height: 34; verticalAlignment: Text.AlignVCenter; text: "СТР."; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
            TText { width: root.cols[2]; height: 34; verticalAlignment: Text.AlignVCenter; text: "ТИП"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
            TText { width: root.enW; height: 34; verticalAlignment: Text.AlignVCenter; text: "ОРИГИНАЛ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
            TText { width: root.ruW; height: 34; verticalAlignment: Text.AlignVCenter; text: "ПЕРЕВОД"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
        }
        Rectangle { y: 33; width: parent.width; height: 1; color: Theme.line }
        ListView {
            id: body
            y: 34; width: parent.width; height: parent.height - 34
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: root.list
            currentIndex: root.list.indexOf(Chapter.selected)
            onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
            delegate: Item {
                id: row
                required property int index
                required property int n
                required property int page
                required property string kind
                required property string text
                required property string ru
                required property bool needs
                required property var errors
                required property bool working
                readonly property bool sel: Chapter.selected === n
                readonly property bool shown: root.match(row)
                property alias field: fld
                width: body.width
                height: shown ? Math.max(38, fld.implicitHeight + 8) + 1 : 0
                visible: shown
                Rectangle { anchors.fill: parent; color: row.sel ? "#0f4d94ff" : "transparent" }
                Rectangle { width: 3; height: parent.height; color: row.sel ? Theme.acc : "transparent" }
                Rectangle { y: parent.height - 1; width: parent.width; height: 1; color: Theme.line }
                Row {
                    height: parent.height - 1
                    TText { width: root.cols[0] + 3; leftPadding: 16; anchors.verticalCenter: parent.verticalCenter; text: row.n; size: 12; w: 600; color: row.sel ? Theme.text : Theme.faint }
                    TText { width: root.cols[1]; anchors.verticalCenter: parent.verticalCenter; text: row.page; size: 12; color: Theme.faint }
                    Row {
                        width: root.cols[2]; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                        Icon { anchors.verticalCenter: parent.verticalCenter; path: row.kind === "sfx" ? Icons.boom : row.kind === "skip" ? Icons.skip : Icons.bubble; size: 13; color: Theme.faint }
                        TText { anchors.verticalCenter: parent.verticalCenter; text: ({ dialog: "реплика", sfx: "звук", skip: "не трогать" })[row.kind]; size: 12; color: Theme.faint }
                    }
                    TText { id: enText; width: root.enW; rightPadding: 16; anchors.verticalCenter: parent.verticalCenter; text: row.text; elide: Text.ElideRight
                        color: row.needs && row.ru !== "-" ? Theme.dim : Theme.faint; lineHeight: 18; lineHeightMode: Text.FixedHeight
                        // «Найти и заменить» в оригинале — найденное подсвечено
                        Rectangle {
                            readonly property var mark: Chapter.findMark
                            visible: mark.n === row.n && mark.original === true
                            z: -1; radius: 3; color: "#59f0b429"
                            x: visible ? enFm.advanceWidth(row.text.substring(0, mark.o)) - 2 : 0
                            width: visible ? Math.min(enFm.advanceWidth(row.text.substr(mark.o, mark.l)) + 4, enText.width - 16 - x) : 0
                            y: (enText.height - height) / 2; height: enFm.height
                        }
                        FontMetrics { id: enFm; font: enText.font } }
                    Item {
                        width: root.ruW; height: parent.height
                        TranslationField { id: fld; table: true; width: parent.width - 14; anchors.verticalCenter: parent.verticalCenter
                            n: row.n; ru: row.ru; kind: row.kind; needs: row.needs; selected: row.sel
                            errors: row.errors; working: row.working
                            onTabbed: (forward) => root.step(row.index, forward)
                            onSpellMenu: (err, sx, sy) => root.spellMenu(row.n, err, sx, sy) }
                    }
                }
                MouseArea { anchors.fill: parent; z: -1; onClicked: Chapter.selected = row.n; onDoubleClicked: { Chapter.selected = row.n; root.back() } }
            }
        }
    }
    TText {
        id: hint
        y: grid.y + grid.height; leftPadding: 18; topPadding: 10; bottomPadding: 10
        size: 12; color: Theme.faint
        text: "Двойной щелчок по строке — открыть её страницу. Перевод правится прямо в таблице и сохраняется, когда уходишь из поля. «-» — оставить как в оригинале."
    }
}
