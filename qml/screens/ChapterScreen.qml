import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import Transbik

// Экран главы: страницы слева, страница посередине, справа — фразы страницы.
// Шаг «Перевод»: между страницами и страницей — панель перевода; вместо страницы можно открыть таблицу всех фраз.
Item {
    id: root
    property alias view: page
    property alias translatePanel: trPanel
    property alias findReplace: findReplace
    property bool panelsHidden: false   // Tab: спрятать все панели, видна только страница
    property bool adding: false         // «Добавить фразу»: обвести текст мышью
    property bool table: false          // шаг «Перевод»: открыта таблица всех фраз главы
    readonly property bool translate: Chapter.step === 2
    readonly property bool result: Chapter.step === 3
    signal openMessages()
    Connections { target: Chapter; function onStepChanged() { Chapter.showLayers(page) } }
    // Кисть шага «Результат»: "" — нет, orig — «Вернуть оригинал», erase — «Стереть». Работает только в виде «Готовая»
    property string brush: ""
    property bool byObject: false       // у кисти режим «По объекту»: обвести рамкой
    property real brushSize: App.setting("brush/size", 24)     // диаметр, точки страницы
    readonly property bool brushCan: result && !Chapter.busy && Chapter.pageResult.started && Chapter.brushCan()
    // ползунок «Размер»: 2…200 точек, 24 — на трети (как в макете)
    function sizeAt(t) { return Math.round(2 + 198 * Math.pow(t, 1.825)) }
    function posOf(sz) { return Math.pow((sz - 2) / 198, 1 / 1.825) }
    // «По объекту»: режим выбранной кисти (кисти нет — берётся «Стереть»)
    function toggleObject() {
        if (!root.brushCan) return
        if (root.brush === "") { root.setBrush("erase"); root.byObject = true; return }
        root.byObject = !root.byObject
    }
    onBrushChanged: if (brush === "") byObject = false
    function setBrush(kind) {
        if (kind === "object") { root.toggleObject(); return }
        if (kind === root.brush || !root.brushCan) { root.brush = ""; return }
        root.brush = kind
        if (Chapter.view !== "ready") Chapter.view = "ready"
        // первый выбор «Стереть» без LaMa — предложить её скачать (один раз)
        if (kind === "erase" && !Models.lamaReady && !Models.lamaDownloading && !App.setting("brush/lamaAsked", false))
            lamaBrushAsk.visible = true
    }
    readonly property string brushHint: byObject ? (brush === "orig" ? "Кисть «Вернуть оригинал» · по объекту: обведи рамкой то, что вернуть"
                                                                     : "Кисть «Стереть» · по объекту: обведи рамкой то, что стереть")
        : brush === "orig" ? "Кисть «Вернуть оригинал»: проведи там, где вернуть исходную картинку"
        : brush === "erase" ? "Кисть «Стереть»: проведи по остатку текста" : ""
    onBrushCanChanged: if (!brushCan) brush = ""
    Connections { target: Chapter; function onViewChanged() { if (Chapter.view !== "ready") root.brush = "" } }
    Shortcut { sequences: ["Esc"]; enabled: root.visible && root.brush !== "" && !lamaBrushAsk.visible; onActivated: root.brush = "" }
    readonly property bool showTable: translate && table
    // идёт ввод текста (поле перевода, ответ ChatGPT, распознанный текст) — клавиши окна ему не мешают
    readonly property bool typing: { const f = Window.activeFocusItem; return f !== null && f.cursorRectangle !== undefined }
    onVisibleChanged: if (!visible) adding = false
    Connections { target: Chapter; function onStepChanged() { root.adding = false; root.table = false; root.brush = "" } }
    Connections { target: Chapter; function onBusyChanged() { if (Chapter.busy) root.adding = false } function onPageChanged() { frames.cancel() } }

    // ---- Страницы слева: миниатюры ----
    Rectangle {
        id: rail
        visible: !root.panelsHidden && !root.showTable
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
                required property string state   // "" | waiting | working — пока идёт поиск или «Старт»
                required property string done    // после «Старт»: "" | ok | warn | error | stale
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
                    // ещё не искали (ждёт очереди) — притушена; ищем сейчас — притушена и крутится кружок
                    Rectangle { anchors.fill: parent; visible: th.state.length > 0; color: "#66151515" }
                    Spinner { anchors.centerIn: parent; visible: th.state === "working"; size: 26; thickness: 2; ring: "#59ececec"; arc: "#ececec" }
                    // готова · проверь · ошибка · перерисовать
                    Rectangle {
                        visible: th.done.length > 0 && th.state.length === 0
                        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 5
                        width: 18; height: 18; radius: 9; color: Theme.deep
                        Icon { anchors.centerIn: parent; size: 11; stroke: 2.4
                            path: th.done === "ok" ? Icons.check : th.done === "stale" ? Icons.redo : Icons.tri
                            color: th.done === "ok" ? Theme.ok : th.done === "warn" ? Theme.warn : th.done === "error" ? Theme.err : Theme.acc }
                        TToolTip { visible: tipArea.containsMouse; text: ({ ok: "готова", warn: "проверь", error: "ошибка", stale: "перерисовать" })[th.done] || "" }
                        MouseArea { id: tipArea; anchors.fill: parent; hoverEnabled: true; onClicked: Chapter.page = th.index }
                    }
                }
                TText { y: 114; width: parent.width; horizontalAlignment: Text.AlignHCenter; text: th.number; size: 11; w: th.cur ? 700 : 500; color: th.cur ? Theme.text : Theme.faint }
                MouseArea { anchors.fill: frame; onClicked: Chapter.page = th.index }
            }
        }
    }

    // ---- Шаг «Перевод»: панель слева и таблица всех фраз ----
    signal openSettings(string section)
    TranslatePanel {
        id: trPanel
        onOpenSettings: root.openSettings("translate")
        onMessage: (t) => root.findMessage(t)
        table: root.showTable
        visible: root.translate && !root.panelsHidden
        x: rail.visible ? rail.width + 1 : 0
        height: parent.height
    }
    TranslateTable {
        visible: root.showTable && !root.panelsHidden
        x: trPanel.x + trPanel.width + 1
        width: parent.width - x; height: parent.height
        onBack: root.table = false
        onOpenErrors: root.openSpellErrors()
        onSpellMenu: (n, err, sx, sy) => root.openSpellMenu(n, err, sx, sy)
    }

    // ---- Страница посередине ----
    Rectangle {
        id: center
        visible: !root.showTable || root.panelsHidden
        readonly property real leftEdge: root.panelsHidden ? 0 : rail.width + 1 + (trPanel.visible ? trPanel.width + 1 : 0)
        x: leftEdge
        width: root.panelsHidden ? parent.width : parent.width - leftEdge - side.width - 1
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
                // Новая страница мягко проявляется; на шаге «Результат» — со слоями готовой страницы
                onPageLoaded: { appear.restart(); Chapter.showLayers(page) }
                NumberAnimation { id: appear; target: page; property: "opacity"; from: 0.4; to: 1; duration: Theme.motion; easing.type: Easing.OutCubic }
                // рамки найденных фраз (на шаге «Найти текст»)
                PhraseFrames {
                    id: frames
                    page: page; k: 1 / snap.xScale
                    visible: (Chapter.step === 1 || Chapter.step === 2) && page.pageSize.width > 0
                    adding: root.adding
                    onMessage: (t) => root.findMessage(t)
                    onAddDone: root.adding = false
                    onNeedModels: root.needModels()
                    onMenuRequested: (n, p) => root.openPhraseMenu(n, frames.mapToItem(root, p.x, p.y))
                }
                // шаг «Результат»: рамки по месту перевода (на «Чистой» не видны)
                ResultFrames {
                    page: page; k: 1 / snap.xScale
                    visible: root.result && page.pageSize.width > 0 && (Chapter.running || Chapter.view !== "clean") && Chapter.pageResult.started
                }
                // идёт «Старт»: кусок, который Qwen стирает сейчас
                QwenPiece { page: page; k: 1 / snap.xScale }
                // кисть шага «Результат»: мазки по странице
                BrushPaint {
                    page: page
                    brush: root.brush
                    byObject: root.byObject
                    size: root.brushSize
                    onLeave: root.brush = ""
                    onFailed: (t) => root.findMessage(t)
                }
            }
        }

        // Кнопки шага «Перевод»: таблица всех фраз; «Найти и заменить» — погашена, пока не сделана
        Pill {
            visible: !root.panelsHidden && root.translate
            x: 16; y: 14
            PillButton { icon: Icons.al; text: "Таблица всех фраз главы"; onClicked: root.table = true }
            PillButton { icon: Icons.find; text: "Найти и заменить"; active: findReplace.opened; onClicked: root.toggleFind() }
        }
        // Кнопки шага «Найти текст»
        Row {
            visible: !root.panelsHidden && Chapter.step === 1
            x: 16; y: 14
            spacing: 8
            TButton {
                visible: !Chapter.busy
                kind: "primary"; icon: Icons.play
                readonly property bool first: Chapter.searchedPages === 0
                text: first ? "Найти текст" : "Найти на новых"
                on: first || Chapter.newPages > 0
                onClicked: root.find(false)
            }
            // идёт поиск: на месте кнопки — «Ищу текст…»
            Rectangle {
                visible: Chapter.busy
                height: 34; width: busyRow.implicitWidth + 28; radius: 8
                color: Theme.raised
                Row {
                    id: busyRow
                    x: 12; anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Spinner { anchors.verticalCenter: parent.verticalCenter; size: 13 }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Ищу текст…"; w: 700; color: Theme.dim }
                }
            }
            Pill {
                PillButton { icon: Icons.redo; text: "Искать заново"; on: !Chapter.busy && Chapter.searchedPages > 0; onClicked: redoDialog.open() }
                PillButton { icon: Icons.plus; text: "Добавить фразу"; active: root.adding; on: !Chapter.busy && Chapter.searchedPages > 0
                    tip: "Программа пропустила текст — обведи его мышью"; onClicked: root.adding = !root.adding }
                PillButton {
                    id: sfxBtn
                    icon: Icons.down; iconSize: 12
                    text: "Звуки: " + ({ translate: "переводить", erase: "только стирать", skip: "не трогать" })[Chapter.sfx]
                    on: !Chapter.busy
                    onClicked: sfxMenu.open()
                }
                Item {
                    width: lang.implicitWidth + 25; height: 28
                    Rectangle { width: 1; height: 28; color: Theme.line }
                    TText { id: lang; x: 13; height: 28; verticalAlignment: Text.AlignVCenter; size: 12; color: Theme.faint
                        text: Chapter.searchedPages > 0 ? "Английский" : "Язык определится при поиске" }
                }
            }
        }
        // Звуки: переводить / только стирать / не трогать (для этой главы)
        Popup {
            id: sfxMenu
            x: 16 + sfxBtn.x + 200; y: 14 + 34 + 6
            padding: 4
            background: Rectangle { radius: 10; color: Theme.raised; border.width: 1; border.color: Theme.line }
            contentItem: Column {
                Repeater {
                    model: [{ v: "translate", t: "Переводить" }, { v: "erase", t: "Только стирать" }, { v: "skip", t: "Не трогать" }]
                    Rectangle {
                        required property var modelData
                        width: 180; height: 28; radius: 6
                        color: ma.containsMouse ? "#294d94ff" : "transparent"
                        Row {
                            leftPadding: 8; spacing: 8; height: 28
                            Item { width: 14; height: 28; Icon { anchors.centerIn: parent; visible: Chapter.sfx === modelData.v; path: Icons.check; size: 12; stroke: 2.2; color: Theme.acc } }
                            TText { height: 28; verticalAlignment: Text.AlignVCenter; text: modelData.t }
                        }
                        MouseArea { id: ma; anchors.fill: parent; hoverEnabled: true; onClicked: { Chapter.sfx = modelData.v; sfxMenu.close() } }
                    }
                }
            }
        }

        // ---- Шаг «Результат»: «Старт», «Перерисовать», «Стереть заново», чистка; виды страницы; кисти ----
        Item {
            visible: !root.panelsHidden && root.result
            x: 16; y: 14; width: parent.width - 32; height: 34
            Row {
                spacing: 8
                TButton {
                    visible: !Chapter.running
                    kind: "primary"; icon: Icons.play; text: "Старт"
                    on: !Chapter.busy && Chapter.toStart > 0
                    onClicked: root.startAll()
                }
                // идёт «Старт»: на месте кнопки — «Идёт «Старт»…»
                Rectangle {
                    visible: Chapter.running
                    height: 34; width: runRow.implicitWidth + 28; radius: 8
                    color: Theme.raised
                    Row {
                        id: runRow
                        x: 12; anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        Spinner { anchors.verticalCenter: parent.verticalCenter; size: 13 }
                        TText { anchors.verticalCenter: parent.verticalCenter; text: "Идёт «Старт»…"; w: 700; color: Theme.dim }
                    }
                }
                Pill {
                    id: actPill
                    readonly property bool can: !Chapter.busy && Chapter.pageResult.started
                    PillButton { icon: Icons.redo; text: "Перерисовать"; on: actPill.can; tip: "Вставить перевод на этой странице заново"
                        onClicked: { const err = Chapter.redraw(false); if (err.length > 0) root.findMessage(err) } }
                    PillButton { icon: Icons.eraser; text: "Стереть заново"; on: actPill.can; tip: "Стереть английский и вставить перевод на этой странице заново"
                        onClicked: { const err = Chapter.redraw(true); if (err.length > 0) root.findMessage(err) } }
                    // чем стирается текст поверх рисунка — в настройках «Чистка и вставка» (пока Qwen нет — LaMa)
                    PillButton { icon: Icons.down; iconSize: 12; text: "Чистка: " + Chapter.cleanerLabel; tip: "Чем стирать текст поверх рисунка — настройки «Чистка и вставка»"
                        onClicked: root.openSettings("clean") }
                }
            }
            // виды страницы; «Сравнить» — зажми и держи: виден оригинал
            Pill {
                id: viewPill
                anchors.right: parent.right
                readonly property bool can: Chapter.pageResult.started && !Chapter.running
                readonly property string shown: Chapter.running || !can ? "original" : Chapter.view
                PillButton { text: "Оригинал"; active: viewPill.shown === "original"; onClicked: Chapter.view = "original" }
                PillButton { text: "Чистая"; active: viewPill.shown === "clean"; on: viewPill.can; tip: viewPill.can ? "" : "Сначала нажми «Старт»"; onClicked: Chapter.view = "clean" }
                PillButton { text: "Готовая"; active: viewPill.shown === "ready"; on: viewPill.can; tip: viewPill.can ? "" : "Сначала нажми «Старт»"; onClicked: Chapter.view = "ready" }
                PillButton {
                    id: compareBtn
                    text: "Сравнить"; active: viewPill.shown === "compare"; on: viewPill.can
                    tip: viewPill.can ? "Зажми и держи — видно оригинал; отпустил — снова готовая" : "Сначала нажми «Старт»"
                    property string before: "ready"
                    MouseArea {
                        anchors.fill: parent; enabled: compareBtn.on
                        onPressed: { compareBtn.before = Chapter.view === "compare" ? "ready" : Chapter.view; Chapter.view = "compare" }
                        onReleased: Chapter.view = compareBtn.before
                        onCanceled: Chapter.view = compareBtn.before
                    }
                }
            }
        }
        // Кисти шага «Результат»: выбранная — синим; «По объекту» — режим кисти (видно на панели кисти над страницей)
        Rectangle {
            visible: !root.panelsHidden && root.result
            x: 16; anchors.verticalCenter: parent.verticalCenter
            width: 42; height: brushCol.implicitHeight + 8; radius: 12; color: Theme.panel
            Column {
                id: brushCol
                x: 4; y: 4; spacing: 2
                TText { width: 34; horizontalAlignment: Text.AlignHCenter; topPadding: 2; bottomPadding: 4; text: "КИСТИ"; size: 9; w: 600; color: Theme.faint; font.letterSpacing: 0.54 }
                Repeater {
                    model: [{ k: "orig", i: Icons.revert, t: "Вернуть оригинал" }, { k: "erase", i: Icons.eraser, t: "Стереть" }, { k: "object", i: Icons.object, t: "По объекту" }]
                    Item {
                        id: bb
                        required property var modelData
                        readonly property bool on: root.brush === modelData.k
                        readonly property bool can: root.brushCan
                        width: 34; height: 34
                        opacity: can ? 1 : 0.5
                        Rectangle { anchors.fill: parent; radius: 8
                            color: bb.on ? Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.18) : bba.containsMouse && bb.can ? Theme.raised : "transparent" }
                        Icon { anchors.centerIn: parent; path: bb.modelData.i; size: 17; color: bb.on ? Theme.acc : bba.containsMouse && bb.can ? Theme.text : Theme.dim }
                        MouseArea { id: bba; anchors.fill: parent; hoverEnabled: true; onClicked: if (bb.can) root.setBrush(bb.modelData.k) }
                        TToolTip { visible: bba.containsMouse; text: bb.modelData.t + (!root.brushCan ? " — после «Старт» на этой странице" : "") }
                    }
                }
            }
        }
        // Панель кисти над страницей: кисть, размер, «По объекту», подсказка
        Pill {
            visible: !root.panelsHidden && root.brush !== ""
            anchors.horizontalCenter: parent.horizontalCenter
            y: 60
            Row {
                height: 28; leftPadding: 8; rightPadding: 8; spacing: 6
                Icon { anchors.verticalCenter: parent.verticalCenter; path: root.brush === "orig" ? Icons.revert : Icons.eraser; size: 14; color: Theme.acc }
                TText { anchors.verticalCenter: parent.verticalCenter; text: root.brush === "orig" ? "Вернуть оригинал" : "Стереть"; size: 12; w: 600 }
            }
            TText { height: 28; verticalAlignment: Text.AlignVCenter; leftPadding: 8; rightPadding: 6; text: "Размер"; size: 12; color: Theme.dim }
            Row {
                width: 110; height: 28; spacing: 8
                TSlider {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 110 - 46 - 8
                    position: root.posOf(root.brushSize)
                    onMoved: (t) => { root.brushSize = root.sizeAt(t); App.setSetting("brush/size", root.brushSize) }
                }
                TText { width: 46; height: 28; verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignRight; text: root.brushSize + " px"; size: 13; w: 600 }
            }
            PillButton { icon: Icons.object; text: "По объекту"; active: root.byObject; tip: "Обвести рамкой надпись или предмет — кисть сработает ровно по контуру"
                onClicked: root.toggleObject() }
            TText { height: 28; verticalAlignment: Text.AlignVCenter; leftPadding: 8; rightPadding: 8; text: "Esc — убрать кисть"; size: 12; color: Theme.faint }
        }
        // Первый выбор «Стереть» без умной заливки: предложить скачать LaMa
        Rectangle {
            id: lamaBrushAsk
            visible: false
            x: 66; anchors.bottom: parent.bottom; anchors.bottomMargin: 62
            width: 330; height: askCol.implicitHeight + 28; radius: 12; color: Theme.panel
            z: 20
            function answer(download) {
                visible = false
                App.setSetting("brush/lamaAsked", true)
                if (download) Models.downloadLama()
            }
            RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" }
            Column {
                id: askCol
                x: 14; y: 14; width: parent.width - 28; spacing: 10
                TText { text: "Скачать умную заливку LaMa?"; size: 14; w: 700 }
                TText { width: parent.width; size: 12; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "С ней «Стереть» дорисовывает рисунок под мазком (на процессоре — несколько секунд на мазок). Без неё — затирает по соседним точкам. ~" + Models.lamaMb + " МБ, один раз." }
                Row {
                    anchors.right: parent.right; spacing: 8
                    TButton { text: "Не сейчас"; onClicked: lamaBrushAsk.answer(false) }
                    TButton { kind: "primary"; text: "Скачать · " + Models.lamaMb + " МБ"; onClicked: lamaBrushAsk.answer(true) }
                }
            }
        }

        TText {
            visible: Chapter.step === 1 || root.result
            x: 16; anchors.bottom: parent.bottom; anchors.bottomMargin: 14
            size: 12; w: 500; color: Theme.faint
            text: "Стр. " + (Chapter.page + 1) + " из " + Chapter.pageCount + (page.pageSize.width > 0 ? " · " + page.pageSize.width + " × " + page.pageSize.height : "")
        }

        // Режим «Добавить фразу»: подсказка над масштабом
        Rectangle {
            visible: root.adding
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 62
            width: addHint.implicitWidth + 24; height: addHint.implicitHeight + 16
            radius: 8; color: Theme.raised
            TText { id: addHint; anchors.centerIn: parent; text: "Обведи текст рамкой: зажми кнопку мыши и растяни. Esc — отмена." }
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

    // ---- Справа: фразы страницы и выбранная фраза ----
    Rectangle {
        id: side
        visible: !root.panelsHidden && !root.showTable
        anchors.right: parent.right
        // как в макете: середина flex 999 1 480px, панель flex 1 1 340px (не шире 380) — панель почти всегда 340;
        // на шаге «Перевод» не шире 400, слева ещё панель перевода 330
        readonly property real avail: parent.width - 108 - 2 - (root.translate ? 330 + 1 : 0)
        readonly property real basis: 340
        readonly property real most: root.translate ? 400 : 380
        width: avail >= 480 + basis ? Math.min(most, basis + (avail - 480 - basis) / 1000) : basis * avail / (480 + basis)
        height: parent.height
        color: Theme.panel
        readonly property bool searched: Chapter.searchedPages > 0 || Chapter.busy
        readonly property var cur: { Chapter.selected; Chapter.phraseCount; return Chapter.pagePhrases.get(Chapter.pagePhrases.indexOf(Chapter.selected)) }

        TranslateSide { anchors.fill: parent; visible: root.translate; active: root.translate && root.visible
            onOpenErrors: root.openSpellErrors()
            onSpellMenu: (n, err, sx, sy) => root.openSpellMenu(n, err, sx, sy) }

        ResultSide { anchors.fill: parent; visible: root.result; brush: root.brush; onOpenMessages: root.openMessages()
            onPickBrush: (k) => root.setBrush(k) }

        Item {
            visible: Chapter.step === 1
            width: parent.width; height: 40
            TText { x: 14; height: 40; verticalAlignment: Text.AlignVCenter; w: 600
                text: "Фразы страницы" + (side.searched ? " <font color='" + Theme.faint + "'>" + Chapter.pagePhrases.count + "</font>" : "")
                textFormat: Text.StyledText }
            TText { anchors.right: parent.right; anchors.rightMargin: 14; height: 40; verticalAlignment: Text.AlignVCenter; size: 12; color: Theme.faint
                visible: side.searched
                text: Chapter.busy ? "пока найдено " + Chapter.phraseCount : "на главе " + Chapter.phraseCount }
        }

        // Ещё не искали
        Column {
            visible: !side.searched && Chapter.step === 1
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

        Column {
            visible: side.searched && Chapter.step === 1
            y: 40; width: parent.width
            // список фраз страницы
            ListView {
                id: plist
                width: parent.width
                height: Math.min(contentHeight, side.height - 40 - (card.visible ? card.height + 13 : freshNote.visible ? freshNote.height + 24 : 0) - (busyNote.visible ? busyNote.height + 24 : 0))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: Chapter.pagePhrases
                currentIndex: Chapter.pagePhrases.indexOf(Chapter.selected)
                onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                delegate: Item {
                    id: row
                    required property int n
                    required property string kind
                    required property string text
                    required property double score
                    required property bool reading
                    required property bool fresh
                    readonly property bool sel: Chapter.selected === n
                    width: plist.width
                    height: 8 + 18 + Math.max(16, sub.implicitHeight) + 8
                    opacity: kind === "skip" ? 0.5 : 1
                    Rectangle { anchors.fill: parent; color: ra.containsMouse && !row.sel ? "#2a2a2a" : "transparent" }
                    Rectangle { width: 3; height: parent.height; color: row.sel ? Theme.acc : "transparent" }
                    TText { x: 11; y: 8; width: 20; text: row.n; size: 12; w: 600; color: row.sel ? Theme.text : Theme.faint }
                    Icon { x: 41; y: 9; path: row.kind === "sfx" ? Icons.boom : Icons.bubble; size: 14; color: Theme.faint }
                    Column {
                        x: 65; y: 8; width: parent.width - 65 - 14
                        // идёт чтение текста в рамке: кружок и «Читаю текст в новой рамке…» (у новой фразы текста ещё нет)
                        Row {
                            visible: row.reading
                            spacing: 8; height: 18
                            Spinner { anchors.verticalCenter: parent.verticalCenter; size: 12; thickness: 2; ring: "#33ffffff"; arc: Theme.acc }
                            TText { anchors.verticalCenter: parent.verticalCenter; text: "Читаю текст в новой рамке…"; w: 600; color: Theme.dim }
                        }
                        TText { visible: !row.reading; width: parent.width; text: row.text; w: row.sel ? 700 : 500; elide: Text.ElideRight; lineHeight: 18; lineHeightMode: Text.FixedHeight }
                        TText { id: sub; width: parent.width; size: 12; color: Theme.faint; lineHeight: 16; lineHeightMode: Text.FixedHeight; wrapMode: Text.WordWrap
                            text: row.fresh ? "новая · следующий свободный номер главы"
                                : ({ dialog: "реплика", sfx: "звук", skip: "не трогать" })[row.kind] + " · " + Math.round(row.score * 100) + "%" }
                    }
                    MouseArea { id: ra; anchors.fill: parent; hoverEnabled: true; onClicked: Chapter.selected = row.n }
                }
            }
            // на странице ничего не нашлось
            TText {
                visible: !Chapter.busy && Chapter.pagePhrases.count === 0
                x: 14; width: parent.width - 28; topPadding: 4
                wrapMode: Text.WordWrap; color: Theme.dim; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
                text: "На этой странице текст не найден."
            }
            // пока идёт поиск — правка недоступна
            Item {
                width: parent.width; height: busyNote.visible ? busyNote.height + 24 : 0
                Rectangle {
                    id: busyNote
                    visible: Chapter.busy
                    x: 14; y: 12; width: parent.width - 28; height: noteText.height + 24
                    radius: 8; color: Theme.raised
                    Icon { x: 12; y: 13; path: Icons.warn; size: 14; color: Theme.dim }
                    TText { id: noteText; x: 36; y: 12; width: parent.width - 48; size: 12; color: Theme.dim; wrapMode: Text.WordWrap
                        lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                        text: "Пока идёт поиск, рамки и страницы не правятся — «Подожди, пока закончится текущая работа». Листать и смотреть можно, найденное появляется сразу." }
                }
            }
            // выбранная фраза
            Item {
                width: parent.width; height: card.visible ? card.height + 13 : freshNote.visible ? freshNote.height + 24 : 0
                Rectangle { y: 6; width: parent.width; height: 1; color: Theme.line; visible: card.visible }
                Rectangle {
                    id: freshNote
                    visible: !Chapter.busy && side.cur.n !== undefined && side.cur.fresh === true
                    x: 14; y: 12; width: parent.width - 28; height: freshText.height + 24
                    radius: 8; color: Theme.raised
                    TText { id: freshText; x: 12; y: 12; width: parent.width - 24; size: 12; color: Theme.dim; wrapMode: Text.WordWrap
                        lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                        text: "Когда прочитается — внизу окна: «Добавлена фраза " + side.cur.n + ": «…». Перевод для неё впиши на шаге «Перевод»». Не прочиталось — текст «?», его можно вписать руками." }
                }
                Column {
                    id: card
                    visible: !Chapter.busy && side.cur.n !== undefined && side.cur.fresh !== true
                    x: 14; y: 13 + 8; width: parent.width - 28
                    spacing: 12
                    bottomPadding: 16
                    Item {
                        width: parent.width; height: 30
                        TText { anchors.verticalCenter: parent.verticalCenter; text: "Фраза " + side.cur.n; size: 14; w: 700 }
                        IconButton { id: moreBtn; anchors.right: parent.right; icon: Icons.dots; tip: "Ещё: удалить фразу"
                            onClicked: root.openPhraseMenu(side.cur.n, moreBtn.mapToItem(root, moreBtn.width - 200 - 8, moreBtn.height + 4)) }
                    }
                    TText { topPadding: 4; text: "РАСПОЗНАННЫЙ ТЕКСТ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
                    Rectangle {
                        width: parent.width; height: 58; radius: 8
                        color: Theme.raised
                        border.width: textEdit.activeFocus ? 1.5 : 0; border.color: Theme.acc
                        TextEdit {
                            id: textEdit
                            x: 11; y: 9; width: parent.width - 22; height: parent.height - 18
                            text: side.cur.text !== undefined ? side.cur.text : ""
                            font.family: Theme.font; font.pixelSize: 13; font.weight: Font.DemiBold
                            color: Theme.text; selectionColor: "#664d94ff"; selectedTextColor: Theme.text
                            wrapMode: TextEdit.Wrap; clip: true
                            // правка сохраняется, когда уходишь из поля (или Ctrl+Enter)
                            onActiveFocusChanged: if (!activeFocus && side.cur.n !== undefined) Chapter.setPhraseText(side.cur.n, text.replace(/\s+/g, " ").trim())
                            Keys.onPressed: (e) => { if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) { focus = false; e.accepted = true } }
                            Keys.onEscapePressed: { text = side.cur.text; focus = false }
                        }
                    }
                    Row {
                        spacing: 8
                        readonly property real sc: side.cur.score !== undefined ? side.cur.score : 0
                        Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3
                            color: parent.sc >= 0.8 ? Theme.ok : parent.sc >= 0.5 ? Theme.warn : Theme.err }
                        TText { text: "Уверенность распознавания " + Math.round(parent.sc * 100) + "%"; size: 12; color: Theme.faint }
                    }
                    TText { topPadding: 4; text: "ТИП"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
                    Segmented {
                        width: parent.width   // плашка во всю ширину, кнопки слева — как в макете
                        items: [{ text: "Реплика", value: "dialog" }, { text: "Звук", value: "sfx" }, { text: "Не трогать", value: "skip" }]
                        value: side.cur.kind
                        onPicked: (v) => Chapter.setPhraseKind(side.cur.n, v)
                    }
                    TText {
                        width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                        lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                        text: "«Не трогать» — не переводится и не стирается. Рамку двигай и тяни за углы на странице — текст в ней прочитается заново. Удалить фразу — правой кнопкой или «⋯»."
                    }
                }
            }
        }
    }

    // ---- Ошибки в переводе: список ошибок главы (справа сверху над страницей) и меню по правой кнопке ----
    function openSpellErrors() {
        if (spellErrors.opened) { spellErrors.close(); return }
        findReplace.close()
        spellErrors.x = (root.showTable ? root.width : center.x + center.width) - 16 - spellErrors.width
        spellErrors.y = 60
        spellErrors.maxHeight = root.height - 60 - 16
        spellErrors.open()
    }
    function openSpellMenu(n, err, sx, sy) {
        const p = root.mapFromGlobal(sx, sy)
        spellMenu.openAt(n, err, p.x, p.y + 4)
    }
    SpellErrors { id: spellErrors }
    // «Найти и заменить» — там же, справа сверху над страницей (в таблице — у правого края)
    function toggleFind() {
        if (findReplace.opened) { findReplace.close(); return }
        spellErrors.close()
        findReplace.x = (root.showTable ? root.width : center.x + center.width) - 16 - findReplace.width
        findReplace.y = 60
        findReplace.open()
    }
    FindReplace { id: findReplace }
    Shortcut { sequences: ["Ctrl+H"]; enabled: root.visible && root.translate; onActivated: root.toggleFind() }
    SpellMenu { id: spellMenu }

    // ---- меню фразы: правая кнопка на рамке или «⋯» в карточке ----
    property int menuN: 0
    function openPhraseMenu(n, p) {
        menuN = n
        phraseMenu.x = Math.max(4, Math.min(p.x, width - phraseMenu.width - 4))
        phraseMenu.y = Math.max(4, Math.min(p.y, height - phraseMenu.height - 4))
        phraseMenu.open()
    }
    Popup {
        id: phraseMenu
        padding: 4
        background: Rectangle { radius: 10; color: Theme.raised; border.width: 1; border.color: Theme.line }
        contentItem: Rectangle {
            implicitWidth: 200; implicitHeight: 28; radius: 6
            color: delArea.containsMouse ? "#294d94ff" : "transparent"
            TText { x: 10; height: 28; verticalAlignment: Text.AlignVCenter; text: "Удалить фразу" }
            TText { anchors.right: parent.right; anchors.rightMargin: 10; height: 28; verticalAlignment: Text.AlignVCenter; text: "Delete"; size: 12; color: Theme.faint }
            MouseArea { id: delArea; anchors.fill: parent; hoverEnabled: true; onClicked: { phraseMenu.close(); Chapter.removePhrase(root.menuN) } }
        }
    }

    // «Старт»; понадобится умная заливка LaMa, а её нет — спросить («Больше не спрашивать» — качать сразу).
    // «Старт» идёт сразу: страницы с текстом поверх рисунка доделаются, когда LaMa скачается; «Отмена» — эти фразы подождут
    // Qwen выбран, а ComfyUI или модели нет (и LaMa нет) — «Для Qwen нужен ComfyUI»: «Скачать» ставит его в фоне, «Старт» идёт
    // сразу, фразы поверх рисунка ждут следующего «Старт»; нет NVIDIA — «Qwen считается только на NVIDIA» и дальше LaMa
    function startAll() {
        const need = Chapter.startNeeds()
        if (need === "nvidia") { comfyDialog.open("nvidia"); return }
        if (need === "comfy" && !Models.qwenDownloading) { comfyDialog.open("comfy"); return }
        if (need === "lama" && !Models.lamaDownloading) {
            if (!Models.autoDownload) { lamaDialog.open(); return }
            Models.downloadLama()
        }
        root.runStart()
    }
    NoComfyDialog {
        id: comfyDialog
        onDownload: { Models.installQwen(Models.comfy.recommended); root.runStart() }
        onUseLama: { App.setSetting("clean/method", "lama"); root.startAll() }
        onCanceled: root.runStart()
    }
    // новая глава: в каких форматах записывать готовые файлы (окно «Новая глава»)
    NewChapterDialog { id: newChapter }
    function askFormats() {
        if (!Chapter.askFormats || newChapter.visible) return
        // проверки других функций (--dev-action) открывают новые главы: окно само соглашается с прошлым выбором
        if (App.devAction !== "" && !App.devAction.startsWith("new-chapter")) { Chapter.setOutput(Chapter.outputDefaultsMap(), false); return }
        newChapter.open()
    }
    Connections { target: Chapter; function onOutputChanged() { root.askFormats() } }
    Component.onCompleted: askFormats()
    function newChapterShown() { return newChapter.visible }       // для проверки
    function newChapterDialog() { return newChapter }
    function comfyAsking() { return comfyDialog.visible ? comfyDialog.kind : "" }     // для проверки (--dev-action qwen-…)
    function comfyAccept() { comfyDialog.accept() }
    function runStart() { const err = Chapter.start(); if (err.length > 0) root.findMessage(err) }
    function lamaAsking() { return lamaDialog.visible }
    function brushAsking() { return lamaBrushAsk.visible }      // для проверки кистей (--dev-action brush-check)
    function brushAnswer(download) { lamaBrushAsk.answer(download) }      // для проверки (--dev-action lama-download)
    function lamaAccept() { lamaDialog.accept() }
    ModelsAskDialog {
        id: lamaDialog
        heading: "Для чистки нужна умная заливка LaMa"
        sub: "Скачается один раз в папку программы. Работать можно дальше — проценты внизу окна."
        itemTitle: "Умная заливка LaMa"
        itemSub: "стирает текст поверх рисунка и в непростых пузырях, без ComfyUI"
        mb: Models.lamaMb
        onDownload: { Models.downloadLama(); root.runStart() }
        onCanceled: root.runStart()
    }
    Connections {
        target: Models
        function onLamaFinished(ok, stopped, message) { if (message.length > 0) root.findMessage(message) }
        function onSamFinished(ok, stopped, message) { if (message.length > 0) root.findMessage(ok ? message + " — обведи ещё раз" : message) }
        function onQwenFinished(ok, stopped, message) { if (message.length > 0) root.findMessage(ok ? message + " — нажми «Старт»" : message) }
    }

    function openRedo() { redoDialog.open() }   // для проверки снимком (--dev-action findredo=…)
    FindRedoDialog { id: redoDialog; onRedoAll: root.find(true); onFindNew: root.find(false) }

    // Найти текст; нет моделей — скачать (с вопросом или без, «Больше не спрашивать»), поиск начнётся сам
    signal findMessage(string text)
    function find(everything) {
        const err = Chapter.findText(everything)
        if (err === "models") { Chapter.findWhenReady(everything); root.needModels() }
        else if (err === "cuda") { Chapter.findWhenReady(everything); if (!Models.cudaDownloading) cudaDialog.open() }
        else if (err.length > 0) root.findMessage(err)
    }
    function needModels() {
        if (Models.downloading)
            return              // уже качаются — дождётся
        if (Models.autoDownload) Models.downloadFind()
        else modelsDialog.open()
    }
    ModelsAskDialog {
        id: modelsDialog
        onDownload: Models.downloadFind()
        onCanceled: Chapter.modelsDone(false, "")
    }
    Connections {
        target: Models
        function onFinished(ok, stopped, message) { Chapter.modelsDone(ok, message) }
        function onCudaFinished(ok, stopped, message) { Chapter.cudaDone(ok, message) }
    }
    // Видеокарта NVIDIA без дополнения CUDA — предложить один раз; поиск ждёт ответа («Не сейчас» — сразу как раньше,
    // «Скачать» — после скачивания и распаковки, уже на CUDA)
    CudaOfferDialog {
        id: cudaDialog
        onDownload: { Models.cudaOffered(); Models.downloadCuda() }
        onLater: { Models.cudaOffered(); Chapter.cudaDone(true, "") }
    }
    Connections {
        target: Chapter
        function onNeedCuda() { cudaDialog.open() }
    }

    // ↑ ↓ и Page Up / Page Down — предыдущая и следующая страница; Ctrl+S — сохранить сейчас
    Shortcut { sequences: ["Up", "PgUp"]; enabled: root.visible; onActivated: Chapter.page = Chapter.page - 1 }
    Shortcut { sequences: ["Down", "PgDown"]; enabled: root.visible; onActivated: Chapter.page = Chapter.page + 1 }
    Shortcut { sequences: [StandardKey.Save]; enabled: root.visible; onActivated: Chapter.save() }
    // Ctrl+Z / Ctrl+Shift+Z (Ctrl+Y) — отменить и вернуть; Esc — снять выбор фразы
    Shortcut { sequences: [StandardKey.Undo]; enabled: root.visible && !root.typing; onActivated: Chapter.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Y"]; enabled: root.visible && !root.typing; onActivated: Chapter.redo() }
    // Esc по порядку: отменить перетаскивание рамки, выйти из «Добавить фразу», снять выбор фразы
    Shortcut {
        sequences: ["Esc"]
        enabled: root.visible && !root.typing && (frames.dragging || root.adding || Chapter.selected > 0 || root.showTable)
        onActivated: { if (frames.cancel()) return; if (root.adding) { root.adding = false; return } if (Chapter.selected > 0) { Chapter.selected = 0; return } root.table = false }
    }
    // Delete — удалить выбранную фразу (то же, что «Удалить фразу» в меню)
    Shortcut { sequences: [StandardKey.Delete]; enabled: root.visible && !root.typing && Chapter.step === 1 && !Chapter.busy && Chapter.selected > 0 && !frames.dragging
        onActivated: Chapter.removePhrase(Chapter.selected) }
}
