import QtQuick
import Transbik

// Шаг «Результат», справа: фразы открытой страницы (перевод крупно, оригинал мелко) и выбранная фраза.
// Пока идёт «Старт» — у фраз видно, чем стёрта и готова ли; ниже — подсказка и ход работы.
// Правка фразы (поле, шрифт, размер, обводка) — следующая часть: в карточке видна, но погашена.
Item {
    id: root
    readonly property var list: Chapter.pagePhrases
    readonly property bool running: Chapter.running
    readonly property var cur: { Chapter.selected; Chapter.phraseCount; Chapter.pageResult; return root.list.get(root.list.indexOf(Chapter.selected)) }
    property string brush: ""            // выбрана кисть — под фразами её описание вместо карточки фразы
    signal openMessages()
    signal pickBrush(string kind)

    Item {
        id: head
        width: parent.width; height: 40
        TText { x: 14; height: 40; verticalAlignment: Text.AlignVCenter; w: 600; textFormat: Text.StyledText
            text: "Фразы <font color='" + Theme.faint + "'>" + root.list.total + "</font>" }
        Segmented {
            visible: !root.running
            anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
            itemHeight: 24
            items: [{ text: "Все", value: false }, { text: "Без перевода " + root.list.missing, value: true }]
            value: root.list.missingOnly
            onPicked: (v) => root.list.missingOnly = v
        }
        TText { visible: root.running; anchors.right: parent.right; anchors.rightMargin: 14; height: 40; verticalAlignment: Text.AlignVCenter
            text: "стр. " + (Chapter.page + 1); size: 12; color: Theme.faint }
    }

    ListView {
        id: plist
        y: 40; width: parent.width
        height: Math.min(contentHeight, root.height - 40 - Math.max(120, (brushes.visible ? brushes.implicitHeight : below.implicitHeight) + 13))
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.list
        currentIndex: root.list.indexOf(Chapter.selected)
        onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Item {
            id: row
            required property int n
            required property string kind
            required property string text
            required property string ru
            required property bool needs
            required property var result
            required property string cls
            readonly property bool sel: Chapter.selected === n
            readonly property bool missing: row.needs && row.ru.length === 0
            // во время «Старт»: чем стёрта фраза и готова ли
            readonly property string how: row.result.how === "fast" ? "стёрто сразу — простой пузырь"
                : row.result.how === "lama" ? "стёрто умной заливкой LaMa"
                : row.result.how === "qwen" ? "стёрто Qwen"
                : (row.result.how === "wait" || (row.result.how === "" && row.cls === "text_free")) && row.result.run === "working"
                    ? (row.cls === "text_free" ? "поверх рисунка — стирает " : "пузырь — стирает ") + (Chapter.cleanerLabel === "LaMa" ? "LaMa" : "Qwen")
                : row.result.how === "wait" ? (row.cls === "text_free" ? "поверх рисунка — ждёт чистки нейросетью" : "пузырь — ждёт чистки нейросетью")
                : row.kind === "skip" ? "не трогать" : row.missing ? "нет перевода — не стирается" : ""
            width: plist.width
            height: 8 + 18 + 16 + 8
            opacity: kind === "skip" ? 0.5 : 1
            Rectangle { anchors.fill: parent; color: row.sel ? "#0f4d94ff" : ra.containsMouse ? "#2a2a2a" : "transparent" }
            Rectangle { width: 3; height: parent.height; color: row.sel ? Theme.acc : "transparent" }
            TText { x: 14; y: 8; width: 20; text: row.n; size: 12; w: 600; color: row.sel ? Theme.text : Theme.faint; lineHeight: 18; lineHeightMode: Text.FixedHeight }
            Icon { x: 44; y: 9; path: row.kind === "sfx" ? Icons.boom : Icons.bubble; size: 14; color: Theme.faint }
            Column {
                x: 68; y: 8; width: parent.width - 68 - 14 - (state.visible ? state.width + 10 : 0)
                TText { width: parent.width; elide: Text.ElideRight; lineHeight: 18; lineHeightMode: Text.FixedHeight
                    text: row.missing ? "нет перевода" : row.kind === "skip" || row.ru.length === 0 ? row.text : row.ru
                    w: row.missing ? 500 : row.sel ? 700 : 500; color: row.missing ? Theme.warn : Theme.text }
                TText { width: parent.width; elide: Text.ElideRight; size: 12; color: Theme.faint; lineHeight: 16; lineHeightMode: Text.FixedHeight
                    text: root.running ? (row.how.length > 0 ? row.how : row.text) : row.text }
            }
            TText {
                id: state
                visible: root.running && row.result.run !== ""
                anchors.right: parent.right; anchors.rightMargin: 14; y: 10
                text: row.result.run === "done" ? "готово" : "идёт"
                size: 11; w: 600; color: row.result.run === "done" ? Theme.ok : Theme.acc
            }
            MouseArea { id: ra; anchors.fill: parent; hoverEnabled: true; onClicked: Chapter.selected = row.n }
        }
    }

    Rectangle { y: plist.y + plist.height + 6; width: parent.width; height: 1; color: Theme.line; visible: below.visible || brushes.visible }

    // ---- выбрана кисть: что делает каждая (макет ResultBrushes) ----
    Column {
        id: brushes
        visible: !root.running && root.brush !== ""
        x: 14; y: plist.y + plist.height + 13; width: parent.width - 28
        spacing: 8
        TText { text: "Кисти шага «Результат»"; size: 14; w: 700 }
        Repeater {
            model: [{ k: "orig", i: Icons.revert, t: "Вернуть оригинал", d: "Где провёл — снова исходная картинка (стёртое сердечко). Перевод остаётся поверх." },
                    { k: "erase", i: Icons.eraser, t: "Стереть", d: "Закрасить остаток текста: с LaMa рисунок дорисуется, без неё — затрётся по соседним точкам." },
                    { k: "object", i: Icons.object, t: "По объекту", d: "Обведи рамкой надпись или предмет — SAM найдёт точный контур, и кисть сработает ровно по нему. Модель ~" + Models.samMb + " МБ качается при первом использовании." }]
            Rectangle {
                id: bc
                required property var modelData
                readonly property bool on: root.brush === modelData.k
                readonly property bool can: true
                width: brushes.width; height: bcRow.implicitHeight + 20; radius: 8
                color: on ? Theme.raised : "transparent"
                border.width: on ? 0 : 1; border.color: Theme.line
                opacity: can ? 1 : 0.55
                Row {
                    id: bcRow
                    x: 12; y: 10; width: parent.width - 24; spacing: 10
                    Icon { path: bc.modelData.i; size: 16; color: bc.on ? Theme.acc : Theme.dim }
                    Column {
                        width: parent.width - 26
                        TText { text: bc.modelData.t; size: 13; w: 600 }
                        TText { width: parent.width; text: bc.modelData.d; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight }
                    }
                }
                MouseArea { anchors.fill: parent; cursorShape: bc.can ? Qt.PointingHandCursor : Qt.ArrowCursor; onClicked: if (bc.modelData.k === "object" || !bc.on) root.pickBrush(bc.modelData.k) }
            }
        }
        TText { width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
            text: "Кисти правят чистую страницу и переживают «Стереть заново». Только в виде «Готовая». Ctrl+Z — отменить мазок. Рамка меньше 4×4 — подсказка «Обведи объект рамкой…»." }
    }

    Column {
        id: below
        visible: root.running || (root.cur.n !== undefined && root.brush === "")
        x: 14; y: plist.y + plist.height + 13; width: parent.width - 28
        spacing: 8

        // ---- идёт «Старт»: подсказка и ход работы ----
        Rectangle {
            visible: root.running
            width: parent.width; height: busyText.height + 20; radius: 8; color: Theme.raised
            Icon { x: 12; y: 11; path: Icons.warn; size: 14; color: Theme.dim }
            TText { id: busyText; x: 36; y: 10; width: parent.width - 48; size: 12; color: Theme.dim; wrapMode: Text.WordWrap
                lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                text: "Пока идёт «Старт», страницы не правятся — «Подожди, пока закончится текущая работа». Листать и смотреть можно." }
        }
        TText {
            visible: root.running
            width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
            text: Chapter.cleanerLabel === "LaMa" ? "Простые пузыри стираются сразу, без нейросети. Текст поверх рисунка стирает умная заливка LaMa. Одна плохая страница не останавливает главу."
                : "Простые пузыри стираются сразу, без нейросети. Текст поверх рисунка Qwen стирает кусками — с запасом вокруг, чтобы видел рисунок. Одна плохая страница не останавливает главу."
        }
        TText { visible: root.running; topPadding: 4; text: "ХОД РАБОТЫ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
        Repeater {
            model: root.running ? Chapter.runLog.slice(-4).reverse() : []
            Row {
                required property var modelData
                spacing: 10
                TText { text: modelData.time; size: 12; color: Theme.faint; font.features: { "tnum": 1 }; lineHeight: 18; lineHeightMode: Text.FixedHeight }
                TText { width: below.width - 70; text: modelData.text; size: 12; color: Theme.dim; elide: Text.ElideRight; lineHeight: 18; lineHeightMode: Text.FixedHeight }
            }
        }
        TText {
            visible: root.running
            text: "Весь ход — в «Сообщениях»"; size: 12; w: 600; color: Theme.acc
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.openMessages() }
        }

        // ---- выбранная фраза (правка — следующая часть, пока погашена) ----
        Item {
            visible: !root.running && root.cur.n !== undefined
            width: parent.width; height: 30
            Row {
                anchors.verticalCenter: parent.verticalCenter
                TText { text: "Фраза " + root.cur.n; size: 14; w: 700 }
                TText { text: " · " + ({ dialog: "реплика", sfx: "звук", skip: "не трогать" })[root.cur.kind]; size: 14; w: 500; color: Theme.faint }
            }
            Row {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                IconButton { size: 28; width: 30; icon: Icons.back; tip: "Предыдущая фраза"; onClicked: Chapter.selectNext(-1) }
                IconButton { size: 28; width: 30; icon: Icons.back; rotation: 180; tip: "Следующая фраза"; onClicked: Chapter.selectNext(1) }
                IconButton { size: 28; width: 30; icon: Icons.dots; enabled: false; opacity: 0.5; tip: "Ещё" }
            }
        }
        Column {
            id: card
            visible: !root.running && root.cur.n !== undefined
            width: parent.width
            spacing: 8
            readonly property var res: root.cur.result !== undefined ? root.cur.result : ({})
            TText { width: parent.width; text: root.cur.text !== undefined ? root.cur.text : ""; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 16; lineHeightMode: Text.FixedHeight }
            // поле перевода — правка на этом шаге в следующей части
            Rectangle {
                width: parent.width; height: 58; radius: 8; color: Theme.raised
                opacity: 0.5
                TText { x: 11; y: 9; width: parent.width - 22; text: root.cur.ru !== undefined ? root.cur.ru : ""; w: 600; wrapMode: Text.Wrap; lineHeight: 19; lineHeightMode: Text.FixedHeight }
            }
            Row {
                spacing: 2; opacity: 0.5; enabled: false
                Repeater {
                    model: [{ t: "Ж" }, { t: "К", i: true }, { t: "Ч", u: true }]
                    Item { required property var modelData; width: 30; height: 28
                        TText { anchors.centerIn: parent; text: modelData.t; w: 700; color: Theme.dim; font.italic: modelData.i === true; font.underline: modelData.u === true
                            font.family: modelData.i === true ? "Georgia" : Theme.font } }
                }
                Item { width: 9; height: 28; Rectangle { x: 4; y: 6; width: 1; height: 16; color: Theme.line } }
                Repeater {
                    model: [{ i: Icons.al, a: "left" }, { i: Icons.ac, a: "center" }, { i: Icons.ar, a: "right" }]
                    Rectangle { required property var modelData; width: 30; height: 28; radius: 7
                        color: modelData.a === "center" ? Theme.hover : "transparent"
                        Icon { anchors.centerIn: parent; path: modelData.i; size: 16; color: modelData.a === "center" ? Theme.text : Theme.dim } }
                }
            }
            // как программа разбила фразу на строки
            Rectangle {
                width: parent.width; height: Math.max(linesText.implicitHeight, 34) + 16; radius: 8; color: Theme.deep
                TText { id: linesText; x: 10; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 20 - 120; size: 12; w: 600; color: Theme.dim
                    lineHeight: 17; lineHeightMode: Text.FixedHeight; wrapMode: Text.Wrap
                    text: card.res.lines !== undefined && card.res.lines.length > 0 ? card.res.lines.join("\n") : "—" }
                Column {
                    anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                    opacity: 0.5
                    TText { anchors.right: parent.right; text: "Править переносы"; size: 12; w: 600; color: Theme.acc }
                    TText { anchors.right: parent.right; text: "строки — авто"; size: 11; color: Theme.faint }
                }
            }
            TText { topPadding: 4; text: "ТЕКСТ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
            Item {
                width: parent.width; height: 32; opacity: 0.5
                TText { width: 72; height: 32; verticalAlignment: Text.AlignVCenter; text: "Шрифт"; color: Theme.dim }
                Rectangle { x: 84; width: parent.width - 84; height: 32; radius: 8; color: Theme.raised
                    TText { x: 10; height: 32; verticalAlignment: Text.AlignVCenter; text: "Как у комикса"; w: 600 }
                    Icon { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; path: Icons.down; size: 14 } }
            }
            Repeater {
                model: [{ t: "Размер", v: "100%" }, { t: "Строки", v: "100%" }, { t: "Поворот", v: "0°" }]
                Item {
                    required property var modelData
                    width: card.width; height: 32; opacity: 0.5
                    TText { width: 72; height: 32; verticalAlignment: Text.AlignVCenter; text: modelData.t; color: Theme.dim }
                    Rectangle { x: 84; y: 14; width: parent.width - 84 - 68; height: 4; radius: 2; color: Theme.raised
                        Rectangle { width: parent.width / 2; height: 4; radius: 2; color: Theme.acc }
                        Rectangle { x: parent.width / 2 - 8; y: -6; width: 16; height: 16; radius: 8; color: "#ffffff" } }
                    TText { anchors.right: parent.right; width: 56; height: 32; verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignRight; text: modelData.v; w: 600 }
                }
            }
            TText { topPadding: 4; text: "ЦВЕТ И ОБВОДКА"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
            Item {
                width: parent.width; height: 30; opacity: 0.5
                TText { width: 72; height: 30; verticalAlignment: Text.AlignVCenter; text: "Буквы"; color: Theme.dim }
                Rectangle { x: 84; y: 4; width: 22; height: 22; radius: 6; color: card.res.fill ? card.res.fill : "#111111"; border.width: 1; border.color: "#26ffffff" }
                TText { x: 84 + 22 + 12; height: 30; verticalAlignment: Text.AlignVCenter; text: "как в оригинале" }
            }
            Item {
                width: parent.width; height: 30; opacity: 0.5
                readonly property bool on: card.res.stroke !== undefined && card.res.stroke.length > 0
                TText { width: 72; height: 30; verticalAlignment: Text.AlignVCenter; text: "Обводка"; color: Theme.dim }
                TSwitch { x: 84; y: 4; checked: parent.on; enabled: false }
                TText { x: 84 + 36 + 12; height: 30; verticalAlignment: Text.AlignVCenter; color: parent.on ? Theme.text : Theme.faint
                    text: parent.on ? Math.round(card.res.strokeW) + " px" : "нет" }
            }
            TText { width: parent.width; text: "Тени, свечение, переход цвета — в мастерской."; size: 12; color: Theme.faint; wrapMode: Text.WordWrap }
        }
    }
}
