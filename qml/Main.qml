import QtQuick
import QtQuick.Window
import QtQuick.Effects
import Transbik

Window {
    id: win
    title: "Transbik 2"
    flags: App.ownFrame ? Qt.Window | Qt.FramelessWindowHint : Qt.Window
    minimumWidth: 1000
    minimumHeight: 640
    color: Theme.bg

    function plural(n, one, few, many) {
        const m10 = n % 10, m100 = n % 100
        return m10 === 1 && m100 !== 11 ? one : (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? few : many
    }
    function openFolder(path) {
        const err = Recent.openFolder(path)
        if (err.length > 0) openError.show(err, path)
    }

    property string screen: "start"   // start | chapter

    // Полный экран (F): окно на весь экран без рамки и заголовка; ещё раз F или Esc — обратно
    property bool fullScreen: false
    property int beforeFull: Window.Windowed
    function toggleFullScreen() {
        if (!fullScreen) { beforeFull = visibility === Window.Maximized ? Window.Maximized : Window.Windowed; fullScreen = true; showFullScreen() }
        else { fullScreen = false; if (beforeFull === Window.Maximized) showMaximized(); else showNormal() }
    }
    readonly property bool dialogOpen: picker.visible || openError.visible || relinkDialog.visible
    Shortcut { sequences: ["F"]; enabled: !win.dialogOpen; onActivated: win.toggleFullScreen() }
    Shortcut { sequences: ["Esc"]; enabled: win.fullScreen && !win.dialogOpen; onActivated: win.toggleFullScreen() }
    // Tab — спрятать все панели, видна только страница; ещё раз — вернуть.
    // Shift+Tab — всё, кроме панели инструментов (она появится в мастерской; пока прячет то же самое)
    Shortcut { sequences: ["Tab", "Shift+Tab"]; enabled: win.screen === "chapter" && !win.dialogOpen && !chapterScreen.typing; onActivated: chapterScreen.panelsHidden = !chapterScreen.panelsHidden }

    Connections {
        target: Recent
        function onChapterOpened(id, folder) {
            const err = Chapter.open(id, folder)
            if (err.length > 0) openError.show(err, folder)
            else win.screen = "chapter"
        }
        function onMovedFound(name, was, now, matched, total, thumb) {
            if (App.devAction.startsWith("movedyes=")) { Recent.continueMoved(); return }
            if (App.devAction.startsWith("movedno=")) { Recent.openAsNew(); return }
            relinkDialog.show(name, was, now, matched, total, thumb)
        }
        function onKnownFound(name, folder, thumb) {
            if (App.devAction.startsWith("movedyes=")) { Recent.continueMoved(); return }
            if (App.devAction.startsWith("movedno=")) { Recent.openAsNew(); return }
            relinkDialog.showKnown(name, folder, thumb)
        }
        function onOpenFailed(message, folder) { openError.show(message, folder) }
    }

    TitleBar {
        id: titleBar
        window: win
        width: parent.width
        visible: !win.fullScreen
        height: win.fullScreen ? 0 : Theme.titleBar
        chapter: win.screen === "chapter"
        chapterName: Chapter.name
        saveState: Chapter.saveState
        step: Chapter.step
        canUndo: Chapter.canUndo
        canRedo: Chapter.canRedo
        onUndoClicked: Chapter.undo()
        onRedoClicked: Chapter.redo()
        releaseCount: Chapter.releaseCount
        busy: Chapter.busy
        onReleaseClicked: { const err = Chapter.release(); if (err.length > 0) Chapter.showMessage(err) }
        onReadyFolderClicked: Chapter.openReadyDir()
        onZipClicked: (ext) => win.zip(ext)
        onFormatsClicked: settingsWindow.openSection("chapter")
        // во время работы уйти на стартовый экран нельзя
        onHomeClicked: { if (Chapter.busy) homeToast.show("Сначала дождись конца работы или нажми «Стоп»"); else win.screen = "start" }
        onSettingsClicked: settingsWindow.openSection(settingsWindow.section)
        onFolderClicked: Chapter.showFolder()
        onStepPicked: (s) => Chapter.step = s
    }

    Item {
        id: body
        anchors.top: titleBar.bottom; anchors.bottom: statusBar.top
        width: parent.width

        StartScreen {
            id: start
            anchors.fill: parent
            visible: win.screen === "start"
            dragging: drop.containsDrag
            onBackToChapter: win.screen = "chapter"
            onPickFolder: { picker.relinkRow = -1; picker.title = "Открыть папку с главой"; picker.open() }
            onRelink: (row, name) => { picker.relinkRow = row; picker.title = "Где теперь папка «" + name + "»?"; picker.open() }
            onOpenFailed: (message) => openError.show(message, "")
            onRemoved: (name) => undoToast.show("«" + name + "» убрана из списка. Папка на месте.")
        }

        ChapterScreen { id: chapterScreen; anchors.fill: parent; visible: win.screen === "chapter"; onFindMessage: (t) => homeToast.show(t)
            onOpenSettings: (s) => settingsWindow.openSection(s); onOpenMessages: messagesPanel.show(true) }
        Toast {
            id: homeToast
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 24
        }

        // Перетащить папку (или любую картинку из неё) в окно — открыть
        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["text/uri-list"]
            onDropped: (d) => { if (d.hasUrls && d.urls.length > 0) win.openFolder(d.urls[0].toString()) }
        }

        // «Собран «Глава 12 · Дождь.zip» — 12 стр., 48 МБ» · «Открыть папку» (макет Zip)
        Toast {
            id: zipToast
            icon: Icons.check
            action: "Открыть папку"
            countdown: false
            seconds: 8
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 24
            onActionClicked: Chapter.openReadyDir()
        }
        ZipAskDialog {
            id: zipAsk
            onWithoutThem: (ext) => win.zipNow(ext, false)
            onReleaseFirst: (ext) => win.zipNow(ext, true)
        }
        Connections {
            target: Chapter
            function onZipFinished(ok, text) { if (ok) zipToast.show(text); else Chapter.showMessage(text) }
        }
        Toast {
            id: undoToast
            action: "Вернуть"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 24
            onActionClicked: Recent.undoRemove()
            onExpired: Recent.forgetUndo()
        }
    }

    // «Сообщения» — справа внизу над строкой состояния
    MessagesPanel {
        id: messagesPanel
        x: win.width - width - 12; y: statusBar.y - height - 6
    }
    StatusBar {
        id: statusBar
        anchors.bottom: parent.bottom
        width: parent.width
        readonly property bool inChapter: win.screen === "chapter"
        bright: inChapter
        ok: inChapter && Chapter.messageOk && !chapterScreen.adding && chapterScreen.brush === ""
        // скачивание моделей — в той же полосе, что и поиск («Стоп» прерывает, скачанное остаётся)
        busy: Chapter.busy || Models.downloading
        busyTitle: Models.downloading ? Models.title : Chapter.busyTitle
        busyPart: Models.downloading ? Models.part : Chapter.busyTotal > 0 ? Chapter.busyDone / Chapter.busyTotal : 0
        busyEta: Models.downloading ? Models.eta : Chapter.busyEta
        device: Chapter.device
        onStopClicked: Models.downloading ? Models.stop() : Chapter.stop()
        error: inChapter && Chapter.messageError && !Chapter.busy
        messagesButton: inChapter
        onMessagesClicked: messagesPanel.opened ? messagesPanel.close() : messagesPanel.show(false)
        text: !inChapter ? (Recent.count === 0 ? "Нет глав" : Recent.count + " " + win.plural(Recent.count, "глава", "главы", "глав"))
            : chapterScreen.adding ? "Добавить фразу: обведи текст мышью"
            : chapterScreen.brush !== "" ? chapterScreen.brushHint
            : Chapter.message.length > 0 ? Chapter.message
            : !Chapter.busy && Chapter.warm === "starting" ? "ComfyUI запускается заранее…"
            : !Chapter.busy && Chapter.warm === "warming" ? "Qwen загружается заранее…"
            : !Chapter.busy && Chapter.warm === "ready" && Chapter.toStart > 0 ? "Qwen уже загружен — «Старт» начнёт сразу"
            : Chapter.searchedPages === 0 ? "Глава открыта: " + Chapter.pageCount + " стр. · текст ещё не искали"
            : "Глава открыта: " + Chapter.pageCount + " стр. · " + Chapter.phraseCount + " " + win.plural(Chapter.phraseCount, "фраза", "фразы", "фраз")
    }

    FolderPicker {
        id: picker
        property int relinkRow: -1
        onChosen: (folder) => {
            const err = relinkRow >= 0 ? Recent.relink(relinkRow, folder) : Recent.openFolder(folder)
            if (err.length > 0) openError.show(err, folder)
        }
    }

    // Окно настроек привязано к главному: держится поверх него
    SettingsWindow { id: settingsWindow; mainWindow: win }

    // Свёрнутые настройки: плашка внизу слева, над строкой состояния. Щелчок — вернуть окно настроек.
    Rectangle {
        id: settingsChip
        visible: settingsWindow.parked
        z: 50
        x: 12
        y: statusBar.y - height - 12
        width: chipRow.implicitWidth + 28; height: 40
        radius: 10
        color: chipArea.pressed ? Theme.darker(Theme.raised) : chipArea.containsMouse ? Theme.lighter(Theme.raised) : Theme.raised
        Behavior on color { ColorAnimation { duration: Theme.motion } }
        activeFocusOnTab: true
        Keys.onReturnPressed: settingsWindow.openSection(settingsWindow.section)
        Accessible.role: Accessible.Button
        Accessible.name: "Развернуть настройки"
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 8; blur: 24; radius: parent.radius; color: "#59000000" }
        Rectangle { anchors.fill: parent; anchors.margins: -2; radius: 12; color: "transparent"; border.width: 2; border.color: Theme.acc; visible: settingsChip.activeFocus }
        Row {
            id: chipRow
            anchors.centerIn: parent
            spacing: 10
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 20.6; height: 20.6; radius: 4.8
                color: Theme.btn
                Rectangle { x: 5.3; y: 5; width: 10; height: 2.75; radius: 0.5; color: "white" }
                Rectangle { x: 8.93; y: 5; width: 2.75; height: 10.65; radius: 0.5; color: "white" }
            }
            TText { anchors.verticalCenter: parent.verticalCenter; text: "Настройки"; w: 700 }
        }
        MouseArea { id: chipArea; anchors.fill: parent; hoverEnabled: true; onClicked: settingsWindow.openSection(settingsWindow.section) }
        TToolTip { visible: chipArea.containsMouse; text: "Развернуть настройки" }
    }
    // Закрытие во время работы (поиск текста, скачивание моделей) — сначала спросить
    readonly property bool working: Chapter.busy || Models.downloading
    property bool closeConfirmed: false
    onClosing: (close) => {
        if (working && !closeConfirmed) {
            close.accepted = false
            closeBusy.open()
            return
        }
        settingsWindow.close()   // закрыли программу — закрываются и настройки
    }
    // окно открыто, а работа кончилась сама — программа закрывается (её и хотели закрыть)
    onWorkingChanged: if (!working && closeBusy.visible) { closeBusy.close(); closeConfirmed = true; win.close() }
    CloseBusyDialog {
        id: closeBusy
        title: (Models.downloading ? Models.title : Chapter.busyTitle).replace(" · ", ", ")
        part: Models.downloading ? Models.part : Chapter.busyTotal > 0 ? Chapter.busyDone / Chapter.busyTotal : 0
        eta: Models.downloading ? Models.eta : Chapter.busyEta
        onCloseAndStop: {
            win.closeConfirmed = true
            Models.stop()        // недокачанное остаётся и продолжится с того же места
            Chapter.close()      // поиск останавливается, найденное и правки сохраняются
            win.close()
        }
    }

    RelinkDialog {
        id: relinkDialog
        function done(err) { if (err.length > 0) openError.show(err, now) }
        onContinueWith: done(Recent.continueMoved())
        onAsNew: done(Recent.openAsNew())
    }

    TDialog {
        id: openError
        icon: Icons.folder
        primaryText: "Выбрать другую папку"
        function show(message, path) {
            const name = path.replace(/[\\/]+$/, "").split(/[\\/]/).pop()
            title = message
            text = message === "В папке нет картинок"
                 ? "В " + (name.length > 0 ? "«" + name + "»" : "этой папке") + " нет JPG, PNG, WebP, AVIF, BMP, гифок, анимированных WebP, APNG и коротких MP4."
                 : "Папку перенесли, переименовали или отключили диск."
            open()
        }
        onAccepted: { picker.relinkRow = -1; picker.title = "Открыть папку с главой"; picker.open() }
    }

    // Края окна для изменения размера. На Windows это делает сама система.
    Repeater {
        model: !App.ownFrame || App.systemChrome || win.visibility !== Window.Windowed ? [] : [
            [Qt.LeftEdge, 0, 0, 0, 1], [Qt.RightEdge, 1, 0, 0, 1], [Qt.TopEdge, 0, 0, 1, 0], [Qt.BottomEdge, 0, 1, 1, 0],
            [Qt.LeftEdge | Qt.TopEdge, 0, 0, 0, 0], [Qt.RightEdge | Qt.TopEdge, 1, 0, 0, 0],
            [Qt.LeftEdge | Qt.BottomEdge, 0, 1, 0, 0], [Qt.RightEdge | Qt.BottomEdge, 1, 1, 0, 0]
        ]
        MouseArea {
            required property var modelData
            readonly property int t: 6
            x: modelData[1] ? win.width - t : 0
            y: modelData[2] ? win.height - t : 0
            width: modelData[3] ? win.width : t
            height: modelData[4] ? win.height : t
            z: modelData[3] || modelData[4] ? 200 : 201
            cursorShape: modelData[3] ? Qt.SizeVerCursor : modelData[4] ? Qt.SizeHorCursor
                       : (modelData[1] === modelData[2] ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
            onPressed: win.startSystemResize(modelData[0])
        }
    }

    // Проверка окна на Windows (сборка для проверок): развернуть, вернуть, полный экран, настройки, кнопка «Развернуть»
    property int devStep: 0
    readonly property var devSteps: [
        ["развернуть", () => win.showMaximized(), () => win.visibility === Window.Maximized],
        ["вернуть", () => win.showNormal(), () => win.visibility === Window.Windowed],
        ["полный экран (F)", () => win.toggleFullScreen(), () => win.visibility === Window.FullScreen],
        ["из полного экрана (Esc)", () => win.toggleFullScreen(), () => win.visibility === Window.Windowed],
        ["открыть настройки", () => settingsWindow.openSection("save"), () => settingsWindow.visible],
        ["раздел «Вид и окно»", () => settingsWindow.openSection("view"), () => settingsWindow.visible],
        ["свернуть настройки своей кнопкой", () => settingsWindow.park(), () => settingsWindow.parked && !settingsWindow.visible && settingsChip.visible],
        ["вернуть настройки щелчком по плашке", () => settingsWindow.openSection(settingsWindow.section), () => settingsWindow.visible && !settingsWindow.parked && !settingsChip.visible],
        ["свернуть настройки средствами Windows", () => settingsWindow.showMinimized(), () => settingsWindow.parked && !settingsWindow.visible],
        ["вернуть настройки", () => settingsWindow.openSection(settingsWindow.section), () => settingsWindow.visible && settingsWindow.visibility === Window.Windowed],
        ["закрыть настройки", () => settingsWindow.close(), () => !settingsWindow.visible],
        ["развернуть после настроек", () => win.showMaximized(), () => win.visibility === Window.Maximized],
        ["полный экран из развёрнутого", () => win.toggleFullScreen(), () => win.visibility === Window.FullScreen],
        ["обратно в развёрнутое", () => win.toggleFullScreen(), () => win.visibility === Window.Maximized],
        ["вернуть", () => win.showNormal(), () => win.visibility === Window.Windowed],
        ["настройки второй раз", () => settingsWindow.openSection("save"), () => settingsWindow.visible],
        ["закрыть настройки", () => settingsWindow.close(), () => !settingsWindow.visible],
        ["кнопка «Развернуть»", () => App.devClickMax(win), () => win.visibility === Window.Maximized],
        ["кнопка «Свернуть в окно»", () => App.devClickMax(win), () => win.visibility === Window.Windowed],
        ["настройки перед закрытием программы", () => settingsWindow.openSection("save"), () => settingsWindow.visible]
    ]
    // Запуск сразу развёрнутым (window/maximized в настройках): программа рисует на всё окно, без полос
    Timer {
        id: devMaxStart
        interval: 1500
        onTriggered: {
            const ok = win.visibility === Window.Maximized
            if (!ok) console.warn("Проверка запуска развёрнутым: окно не развёрнуто")
            if (App.devCheckClient(win, "сразу после запуска развёрнутым") && ok) App.devLog("Запуск развёрнутым [maxstart-ok]")
            win.close()
        }
    }
    // Последний шаг проверки: закрыть главное окно при открытых настройках — программа должна закрыться целиком
    Timer { id: devStuck; interval: 3000; onTriggered: { console.warn("Проверка окна: программа не закрылась вместе с главным окном"); Qt.quit() } }
    Timer {
        id: devStates
        interval: 500; repeat: true
        property bool acted: false
        onTriggered: {
            const st = win.devSteps[win.devStep]
            if (!acted) { App.devLog("шаг: " + st[0]); st[1](); acted = true; return }
            if (!st[2]()) console.warn("Проверка окна: не получилось — " + st[0])
            App.devCheckClient(win, "после шага «" + st[0] + "»")
            acted = false
            if (++win.devStep >= win.devSteps.length) { stop(); App.devLog("Проверка окна пройдена [window-check-ok]"); devStuck.start(); win.close() }
        }
    }

    // Проверка движка страницы на экране: пробные слои, 100% и сверка показанного с эталоном
    Timer {
        id: devLayers
        interval: 700; repeat: true
        property int n: 0
        onTriggered: {
            if (n === 0) { App.devDemoLayers(chapterScreen.view); chapterScreen.panelsHidden = App.devAction === "layers-check" }
            if (n === 1 && App.devAction === "layers-check-panels") chapterScreen.view.setZoomPercent(100)
            if (n === 3 && App.devAction === "layers-check-panels") App.devCheckShown(chapterScreen.view)
            if (n === 1 && App.devAction === "layers-check") chapterScreen.view.setZoomPercent(100)
            if (n === 3 && App.devAction === "layers-check") App.devCheckShown(chapterScreen.view)
            if (++n > 3) stop()
        }
    }

    // Проверка резкости отдалённой страницы: пробные слои, масштаб 40% и 23%, сверка с качественным уменьшением
    Timer {
        id: devSharp
        interval: 800; repeat: true
        property int n: 0
        onTriggered: {
            if (n === 0) { App.devDemoLayers(chapterScreen.view); chapterScreen.panelsHidden = App.devAction === "sharp-check" }
            if (n === 1) chapterScreen.view.setZoomPercent(40)
            if (n === 2) App.devCheckSharp(chapterScreen.view)
            if (n === 3) chapterScreen.view.setZoomPercent(23)
            if (n === 4) App.devCheckSharp(chapterScreen.view)
            if (++n > 4) stop()
        }
    }

    Timer { id: devTimer; interval: 600; onTriggered: { Chapter.page = 2; chapterScreen.view.setZoomPercent(300) } }

    // Проверка шага «Найти текст»: find=папка — искать на новых; после поиска выбрать первую фразу страницы
    // framecheck=папка: поиск, потом правка рамок по шагам (ждёт конца каждого чтения) — итог в журнал
    Timer {
        id: devFrames
        interval: 150; repeat: true
        property int st: 0
        property var keep: ({})
        property bool bad: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("frame-check: не прошло — " + what) } }
        function row(n) { return Chapter.pagePhrases.get(Chapter.pagePhrases.indexOf(n)) }
        function idle() { for (let i = 0; i < Chapter.pagePhrases.count; ++i) if (Chapter.pagePhrases.get(i).reading) return false; return true }
        onTriggered: {
            if (Chapter.busy || !idle()) return
            const P = Chapter.pagePhrases
            switch (st) {
            case 0:
                if (Chapter.isOpen && Chapter.searchedPages === 0 && !keep.asked) { keep.asked = true; chapterScreen.find(false); return }
                if (P.count === 0) return
                keep = { total: Chapter.phraseCount, p2: P.get(1) }
                ok(Chapter.nextNumber === keep.total + 1, "следующий номер")
                ok(Chapter.setPhraseBox(keep.p2.n, keep.p2.bx, keep.p2.by, keep.p2.bw, Math.round(keep.p2.bh / 2)) === "", "рамка принята")
                ok(row(keep.p2.n).reading, "идёт чтение")
                break
            case 1: {
                const r = row(keep.p2.n)
                App.devLog("frame-check: половина рамки прочитана как «" + r.text + "»")
                ok(r.text !== keep.p2.text && r.text.indexOf("ABOUT") >= 0 && r.text.indexOf("RAIN") < 0, "перечитан текст половины рамки")
                ok(r.manual && r.kind === keep.p2.kind, "рамка ручная, тип прежний")
                keep.half = r.text
                Chapter.undo()
                ok(row(keep.p2.n).bh === keep.p2.bh && row(keep.p2.n).text === keep.p2.text, "Ctrl+Z: рамка и текст прежние")
                Chapter.redo()
                ok(row(keep.p2.n).bh === Math.round(keep.p2.bh / 2) && row(keep.p2.n).text === keep.half, "Ctrl+Y: рамка и прочитанный текст")
                ok(Chapter.addPhrase(1000, 480, 110, 90) === "", "добавлена на пустом месте")
                keep.a = keep.total + 1
                ok(Chapter.selected === keep.a && row(keep.a).fresh && row(keep.a).reading, "новая выбрана, читается")
                ok(P.get(P.count - 1).n === keep.a, "новая — в конце списка")
                break
            }
            case 2: {
                ok(row(keep.a).text === "?" && !row(keep.a).fresh, "не прочиталось — «?»")
                const p3 = P.get(2)
                ok(Chapter.addPhrase(p3.bx, p3.by, p3.bw, p3.bh) === "", "добавлена на тексте")
                keep.b = keep.total + 2
                break
            }
            case 3: {
                App.devLog("frame-check: новая на тексте прочитана как «" + row(keep.b).text + "»")
                ok(row(keep.b).text === P.get(2).text, "новая на тексте прочитана")
                ok(Chapter.addPhrase(10, 10, 5, 5) === "small", "маленькая рамка")
                Chapter.removePhrase(keep.a)
                ok(P.indexOf(keep.a) < 0 && row(keep.b).n === keep.b && Chapter.nextNumber === keep.b + 1, "удалена, номера на месте")
                Chapter.undo(); ok(P.indexOf(keep.a) >= 0, "Ctrl+Z вернул удалённую")
                Chapter.redo(); ok(P.indexOf(keep.a) < 0, "Ctrl+Y удалил снова")
                const q = row(keep.p2.n)
                Chapter.setPhraseBox(q.n, q.bx, q.by, q.bw, keep.p2.bh)
                Chapter.setPhraseBox(q.n, q.bx, q.by, q.bw, Math.round(keep.p2.bh / 2))
                break
            }
            case 4: {
                ok(row(keep.p2.n).text === keep.half, "два чтения подряд: текст последней рамки")
                const q = row(keep.p2.n)
                Chapter.setPhraseBox(q.n, -50, -50, 3, 3)
                ok(row(q.n).bx === 0 && row(q.n).by === 0 && row(q.n).bw === 8 && row(q.n).bh === 8, "рамка у края и не меньше 8")
                Chapter.setPhraseBox(q.n, 5000, 5000, 100, 50)
                ok(row(q.n).bx === Chapter.pageSize.width - 100 && row(q.n).by === Chapter.pageSize.height - 50, "рамка не за краем")
                break
            }
            case 5:
                Chapter.undo(); Chapter.undo()
                ok(row(keep.p2.n).text === keep.half, "после отмен — текст половины")
                ok(Chapter.save(), "записано")
                stop()
                App.devLog("Проверка правки рамок" + (bad ? " [frames-bad]" : " [frames-ok]"))
                return
            }
            ++st
        }
    }
    Timer {
        id: devFind
        interval: 500; repeat: true
        property int n: 0
        onTriggered: {
            if (n === 1) chapterScreen.find(false)
            if (n > 2 && !Chapter.busy && Chapter.pagePhrases.count > 0 && App.devAction.startsWith("findredo")) { chapterScreen.openRedo(); stop() }
            if (n > 2 && !Chapter.busy && Chapter.pagePhrases.count > 0 && App.devAction.startsWith("findsel")) { Chapter.selected = Chapter.pagePhrases.get(0).n; stop() }
            // findcheck: правка, отмена, повтор, сохранение и «Найти на новых» без новых страниц — итог в журнал
            if (n > 2 && !Chapter.busy && Chapter.phraseCount > 0 && App.devAction.startsWith("findcheck")) {
                stop()
                const total = Chapter.phraseCount, first = Chapter.pagePhrases.get(0)
                let ok = true, bad = false
                Chapter.setPhraseKind(first.n, "skip"); ok = ok && Chapter.pagePhrases.get(0).kind === "skip"
                if (!ok) { App.devLog("find-check: шаг 1 не прошёл"); ok = true; bad = true }
                Chapter.setPhraseText(first.n, "EDITED"); ok = ok && Chapter.pagePhrases.get(0).text === "EDITED"
                if (!ok) { App.devLog("find-check: шаг 2 не прошёл"); ok = true; bad = true }
                Chapter.undo(); ok = ok && Chapter.pagePhrases.get(0).text === first.text && Chapter.pagePhrases.get(0).kind === "skip"
                if (!ok) { App.devLog("find-check: шаг 3 не прошёл"); ok = true; bad = true }
                Chapter.undo(); ok = ok && Chapter.pagePhrases.get(0).kind === first.kind
                if (!ok) { App.devLog("find-check: шаг 4 не прошёл"); ok = true; bad = true }
                Chapter.redo(); ok = ok && Chapter.pagePhrases.get(0).kind === "skip"
                if (!ok) { App.devLog("find-check: шаг 5 не прошёл"); ok = true; bad = true }
                ok = ok && Chapter.findText(false) === "" && !Chapter.busy && Chapter.phraseCount === total   // новых страниц нет
                if (!ok) { App.devLog("find-check: шаг 6 не прошёл"); ok = true; bad = true }
                Chapter.undo(); Chapter.undo(); ok = ok && Chapter.phraseCount === 0   // поиск — один шаг: глава как до него
                if (!ok) { App.devLog("find-check: шаг 7 не прошёл"); ok = true; bad = true }
                Chapter.redo(); Chapter.redo(); ok = ok && Chapter.phraseCount === total
                if (!ok) { App.devLog("find-check: шаг 8 не прошёл"); ok = true; bad = true }
                ok = ok && Chapter.save()
                if (!ok) { App.devLog("find-check: шаг 9 не прошёл"); ok = true; bad = true }
                App.devLog("Проверка шага «Найти текст»: фраз " + total + (ok && !bad ? " [find-ok]" : " [find-bad]"))
            }
            ++n
        }
    }

    // Шаг «Перевод» как в макете: translate — принят ответ на часть 1 без № 12; translate-warn — потом вставлен ответ
    // на часть 2 с нумерацией с 1; translate-table — таблица всех фраз главы
    Timer {
        id: devTranslate
        interval: 400
        onTriggered: {
            const answer = Chapter.devTranslateDemo(App.devAction !== "translate-warn")
            Chapter.step = 2
            Chapter.page = 2
            Chapter.part = 0
            Chapter.copyText(false)
            Chapter.pasteAnswer(answer)
            chapterScreen.translatePanel.answer = answer
            Chapter.selected = 9
            if (App.devAction === "translate-warn") {
                const warn = "1. ТЫ ВЕСЬ ПРОМОК.\n2. Я ЖЕ ГОВОРИЛА.\n3. КАП-КАП\n4. ДАЙ ПОЛОТЕНЦЕ.\n5. СПАСИБО...\n6. ОЙ.\n"
                    + "7. ЧТО БЫ Я БЕЗ ТЕБЯ ДЕЛАЛ?\n8. ОЧЕНЬ СМЕШНО.\n9. ЗЕВ\n10. СПОКОЙНОЙ НОЧИ.\n11. ДО ЗАВТРА!"
                Chapter.part = 1
                Chapter.copyText(false)
                Chapter.pasteAnswer(warn)
                chapterScreen.translatePanel.answer = warn
            }
            if (App.devAction === "translate-table") { chapterScreen.table = true; Chapter.selected = 10 }
            if (App.devAction === "translate-check") devTranslateCheck.start()
            if (App.devAction.startsWith("translate-find")) devFind2.start()
            if (App.devAction === "translate-spell") devSpell.start()
            if (App.devAction === "translate-spell-check") devSpellCheck.start()
        }
    }
    // Ошибки в переводе как в макете SpellMenu: список ошибок главы, выбрана фраза 10, меню по слову с ошибкой
    Timer {
        id: devSpell
        interval: 200; repeat: true
        onTriggered: {
            if (Chapter.spellCount === 0) return   // словарь ещё проверяет
            stop()
            const e = Chapter.spellList.find(x => x.n === 10)
            if (!e) { App.devLog("translate-spell: у фразы 10 нет ошибки"); return }
            Chapter.showSpellError(10, e.word)
            chapterScreen.openSpellErrors()
            const g = chapterScreen.mapToGlobal(chapterScreen.width - 340 + 96, 214)
            chapterScreen.openSpellMenu(10, e, g.x, g.y - 4)
        }
    }
    // Перевод моделью с пробной моделью (tools/fake_model.py на порту 18734):
    // translate-model — как в макете TranslateModel (часть 1 готова, часть 2 переводится, стр. 8);
    // translate-model-check — перевод, повтор пропущенного номера, Ctrl+Z одним шагом, «Отменить вставку», ошибки,
    // модель зациклилась, «Стоп»
    Timer {
        id: devModel
        interval: 300; repeat: true
        property int n: 0
        property bool bad: false
        property bool check: App.devAction === "translate-model-check"
        property int wait: 0
        function ok(c, what) { if (!c) { bad = true; App.devLog("model-check: не прошло — " + what) } }
        function ru(num) { return Chapter.allPhrases.get(Chapter.allPhrases.indexOf(num)).ru }
        function translated() { let k = 0; for (let i = 0; i < Chapter.allPhrases.count; ++i) { const p = Chapter.allPhrases.get(i); if (p.needs && p.ru.length > 0) ++k } return k }
        function runModel(model) { App.setSetting("model/name", model); return Chapter.translateModel() }
        onTriggered: {
            if (n === 0) {
                Chapter.devTranslateDemo(false)
                Chapter.step = 2
                App.setSetting("model/url", "http://127.0.0.1:18734/v1")
                Chapter.method = "model"
                Chapter.page = 7
                if (!check) { runModel("slow"); stop(); Chapter.selected = 31; return }
                ok(Chapter.modelTodo === 47 && Chapter.modelParts.length === 2, "до перевода: фраз " + Chapter.modelTodo + ", частей " + Chapter.modelParts.length)
                ok(runModel("") === "", "перевод начался")
                n = 1
                return
            }
            if (!check) return
            if (Chapter.modelRunning && n !== 20) return            // ждём конца работы
            if (n === 1) {
                ok(translated() === 47 && ru(1) === "ПОДОЖДИ!" && ru(7) === "-" && ru(11) === "БУМ!" && ru(8) === "", "переведено " + translated() + ": " + ru(1) + " / " + ru(7))
                ok(Chapter.pasted.kind === "ok" && Chapter.pasted.from === "model" && Chapter.pasted.lines[0].text === "Модель перевела 47 из 47 фраз.", "итог: " + JSON.stringify(Chapter.pasted))
                ok(Chapter.message === "Переведено моделью: 47 из 47", "сообщение: " + Chapter.message)
                ok(Chapter.modelParts.every(p => p.state === "done"), "части готовы")
                ok(Chapter.modelState.status === "ok" && Chapter.modelState.model === "qwen3-14b" && Chapter.modelState.loaded, "связь: " + JSON.stringify(Chapter.modelState))
                Chapter.undo()                                       // весь перевод моделью — один шаг
                ok(translated() === 0, "Ctrl+Z: осталось переведённых " + translated())
                Chapter.redo()
                ok(translated() === 47 && Chapter.canUndoPaste, "Ctrl+Y")
                Chapter.undoPaste()
                ok(translated() === 0, "«Отменить вставку»: осталось " + translated())
                ok(runModel("skip") === "", "перевод с пропуском")
            }
            if (n === 2) {
                ok(translated() === 47, "пропущенный номер спрошен ещё раз: переведено " + translated())
                Chapter.undoPaste()
                ok(runModel("badkey") === "", "перевод с плохим ключом")
            }
            if (n === 3) {
                ok(Chapter.pasted.kind === "error" && Chapter.pasted.lines[0].text.startsWith("Сервис не принял ключ (ошибка 401)") && translated() === 0, "ошибка ключа: " + JSON.stringify(Chapter.pasted))
                ok(runModel("junk") === "", "ответ не списком")
            }
            if (n === 4) {
                ok(Chapter.pasted.kind === "error" && Chapter.pasted.lines[0].text === "Модель ответила не списком «номер. перевод». Попробуй другую модель или нажми ещё раз.", "не список: " + JSON.stringify(Chapter.pasted))
                ok(runModel("loop") === "", "модель, которая ходит по кругу")
            }
            if (n === 5) {
                // зациклилась в рассуждениях — оборвана сразу, с понятной ошибкой (а не через час)
                ok(Chapter.pasted.kind === "error" && Chapter.pasted.lines[0].text.startsWith("Модель зациклилась") && translated() === 0, "зацикливание: " + JSON.stringify(Chapter.pasted))
                ok(runModel("slow") === "", "медленная модель")
                n = 19
            }
            if (n === 20) {
                if (Chapter.modelParts[0].state !== "done") return   // ждём, пока готова часть 1
                Chapter.stop()
                ok(!Chapter.modelRunning && !Chapter.busy, "«Стоп» остановил")
                const k = translated()
                ok(k > 0 && k < 47, "готовые части остались: " + k)
                ok(Chapter.message.startsWith("Перевод моделью остановлен: модель перевела"), "сообщение: " + Chapter.message)
                ok(Chapter.save(), "запись")
                App.devLog("Проверка перевода моделью" + (bad ? " [model-bad]" : " [model-ok]"))
                stop()
                return
            }
            ++n
        }
    }
    // Проверка ошибок в программе (словарь без интернета): ошибка найдена, исправление вариантом и Ctrl+Z,
    // «Пропустить это слово везде», выключение проверки
    Timer {
        id: devSpellCheck
        interval: 200; repeat: true
        property int n: 0
        property bool bad: false
        property var err
        function ok(c, what) { if (!c) { bad = true; App.devLog("spell-check: не прошло — " + what) } }
        function ru(num) { return Chapter.allPhrases.get(Chapter.allPhrases.indexOf(num)).ru }
        onTriggered: {
            if (n === 0) {
                if (Chapter.spellCount === 0) return             // словарь ещё проверяет
                ok(Chapter.spellCount === 1, "ошибок " + Chapter.spellCount + ": " + JSON.stringify(Chapter.spellList))
                err = Chapter.spellList[0]
                ok(err.n === 10 && err.word === "НАЧЕНТСЯ" && err.kind === "spell" && err.fix.indexOf("НАЧНЕТСЯ") >= 0, "ошибка в № 10: " + JSON.stringify(err))
                const row = Chapter.pagePhrases.get(Chapter.pagePhrases.indexOf(10))
                ok(row.errors.length === 1 && row.errors[0].o === 14, "ошибка у фразы в списке справа")
                ok(Chapter.pagePhrases.get(Chapter.pagePhrases.indexOf(11)).errors.length === 0, "звук не проверяется")
                Chapter.applyFix(10, err.o, err.l, "НАЧНЕТСЯ")
                ok(ru(10) === "ДОЖДЬ ВОТ-ВОТ НАЧНЕТСЯ...", "исправление вариантом: " + ru(10))
            }
            if (n === 3) {
                ok(Chapter.spellCount === 0, "после исправления ошибок " + Chapter.spellCount)
                Chapter.undo()
                ok(ru(10) === "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", "Ctrl+Z исправления")
            }
            if (n === 5) {
                ok(Chapter.spellCount === 1, "после Ctrl+Z ошибок " + Chapter.spellCount)
                Chapter.ignoreWord("НАЧЕНТСЯ")
                ok(JSON.stringify(App.setting("spell/words")) === JSON.stringify(["начентся"]), "свой словарь: " + JSON.stringify(App.setting("spell/words")))
            }
            if (n === 6) {
                ok(Chapter.spellCount === 0, "«Пропустить везде»: ошибок " + Chapter.spellCount)
                App.setSetting("spell/words", [])
            }
            if (n === 7) {
                ok(Chapter.spellCount === 1, "слово убрано из своего словаря: ошибок " + Chapter.spellCount)
                App.setSetting("spell/on", false)
            }
            if (n === 8) {
                ok(Chapter.spellCount === 0 && !Chapter.spellOn, "проверка выключена")
                App.setSetting("spell/on", true)
            }
            if (n === 9) {
                ok(Chapter.spellCount === 1, "проверка включена снова")
                App.devLog("Проверка ошибок в переводе" + (bad ? " [spell-bad]" : " [spell-ok]"))
                stop()
            }
            if (n > 0 || Chapter.spellCount > 0) ++n
        }
    }
    // «Найти и заменить»: translate-find — как в макете FindReplace; translate-find-check — поиск, замена, «Заменить всё»
    // одним шагом отмены, в оригинале — только искать, «Эта страница», регистр
    Timer {
        id: devFind2
        interval: 300
        property bool bad: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("find-check: не прошло — " + what) } }
        function ru(num) { return Chapter.allPhrases.get(Chapter.allPhrases.indexOf(num)).ru }
        onTriggered: {
            const f = chapterScreen.findReplace
            chapterScreen.toggleFind()
            f.findText = "ДОЖДЬ"
            f.replaceText = "ЛИВЕНЬ"
            f.wholeWord = true
            f.refresh()
            if (App.devAction === "translate-find") { Chapter.page = 0; f.findNext(1); return }
            // все «Я» целым словом в переводе главы
            f.findText = "Я"; f.refresh()
            const ya = f.matches.length
            ok(ya === 3, "«Я» целым словом: " + ya)   // «Я ЗАМЕТИЛ.», «Я ЖЕ ГОВОРИЛА.», «ЧТО БЫ Я БЕЗ ТЕБЯ ДЕЛАЛ?»; не внутри слов
            f.findText = "ДОЖДЬ"; f.refresh()
            ok(f.matches.length === 1 && f.matches[0].n === 10, "«ДОЖДЬ»: " + JSON.stringify(f.matches))
            Chapter.page = 0
            f.findNext(1)
            ok(Chapter.page === 2 && Chapter.selected === 10 && Chapter.findMark.n === 10 && Chapter.findMark.o === 0, "Найти далее: стр. " + (Chapter.page + 1) + ", № " + Chapter.selected)
            ok(Chapter.message === "Найдено 1 в переводе главы · показана 1-я: № 10, стр. 3", "строка внизу: " + Chapter.message)
            f.replaceOne()
            ok(ru(10) === "ЛИВЕНЬ ВОТ-ВОТ НАЧЕНТСЯ...", "Заменить: " + ru(10))
            Chapter.undo()
            ok(ru(10) === "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", "Ctrl+Z замены")
            // «Заменить всё»: «.» → «!» во всей главе — один шаг
            f.wholeWord = false
            f.findText = "."; f.replaceText = "!"; f.refresh()
            const dots = f.matches.length
            ok(dots > 20, "точек: " + dots)
            f.replaceAll()
            ok(f.matches.length === 0 && ru(2) === "МЫ ОПЯТЬ ОПОЗДАЕМ!" && ru(10) === "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ!!!", "Заменить всё: " + ru(2) + " / " + ru(10))
            ok(Chapter.message === "Заменено " + dots + ": «.» → «!»", "строка внизу: " + Chapter.message)
            Chapter.undo()
            ok(ru(2) === "МЫ ОПЯТЬ ОПОЗДАЕМ." && ru(10) === "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", "Ctrl+Z «Заменить всё» одним шагом")
            // в оригинале — только искать
            f.original = true; f.findText = "rain"; f.refresh()
            ok(f.matches.length === 1 && !f.canReplace, "в оригинале: " + f.matches.length + ", заменить " + f.canReplace)
            f.matchCase = true; f.refresh()
            ok(f.matches.length === 0, "регистр: " + f.matches.length)
            f.matchCase = false; f.original = false
            // эта страница
            f.findText = "!"; f.pageOnly = true; Chapter.page = 0; f.refresh()
            ok(f.matches.length === 1 && f.matches[0].n === 1, "эта страница: " + JSON.stringify(f.matches))
            f.close()
            ok(Chapter.findMark.n === undefined, "закрыто — подсветки нет")
            App.devLog("Проверка «Найти и заменить»" + (bad ? " [findrep-bad]" : " [findrep-ok]"))
        }
    }
    // Проверка шага «Перевод» в программе: части, вставка, правка, отмена, «съехал», запись и открытие заново
    Timer {
        id: devTranslateCheck
        interval: 300
        property int n: 0
        property bool bad: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("translate-check: не прошло — " + what) } }
        function ru(num) { return Chapter.allPhrases.get(Chapter.allPhrases.indexOf(num)).ru }
        onTriggered: {
            if (n === 0) {
                ok(Chapter.parts.length === 2 && Chapter.parts[0] === "Часть 1 из 2 · стр. 1–10 · 36 фраз" && Chapter.parts[1] === "Часть 2 из 2 · стр. 11–12 · 11 фраз", "части: " + Chapter.parts)
                ok(Chapter.toTranslate === 47 && Chapter.untranslated === 1, "счётчики после вставки: " + Chapter.toTranslate + " / " + Chapter.untranslated)
                ok(Chapter.pasted.kind === "ok" && Chapter.pasted.lines[0].text === "Принято 35 фраз. Без перевода осталась 1: <w>№ 12</w> на стр. 3.", "итог вставки: " + JSON.stringify(Chapter.pasted))
                ok(ru(7) === "-" && ru(9) === "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!" && ru(8) === "" && ru(38) === "ТЫ ВЕСЬ ПРОМОК.", "перевод фраз")
                // фокус в поле выбранной фразы справа
                const f = win.activeFocusItem
                ok(f !== null && f.cursorRectangle !== undefined && f.text === "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!", "фокус в поле фразы 9")
                // «Без перевода» на странице 3: одна фраза
                Chapter.pagePhrases.missingOnly = true
                ok(Chapter.pagePhrases.count === 1 && Chapter.pagePhrases.get(0).n === 12, "фильтр «Без перевода»")
                // правка фразы и отмена
                Chapter.setTranslation(12, "  ЗНАЮ. Я БЫСТРО.  ")
                ok(ru(12) === "ЗНАЮ. Я БЫСТРО." && Chapter.untranslated === 0, "правка фразы 12")
                ok(Chapter.pagePhrases.count === 1, "переведённая фраза не пропадает сразу из «Без перевода»")
                Chapter.undo()
                ok(ru(12) === "" && Chapter.untranslated === 1, "отмена правки")
                Chapter.pagePhrases.missingOnly = false
                // «Только без перевода» — одна фраза
                ok(Chapter.copyText(true) === "", "копирование «Только без перевода»")
                // ответ части 2, пронумерованный с 1: предупреждение, «съехал», отмена вставки
                Chapter.part = 1
                ok(Chapter.copyText(false) === "", "копирование части 2")
                Chapter.pasteAnswer("1. ТЫ ВЕСЬ ПРОМОК.\n2. Я ЖЕ ГОВОРИЛА.\n3. КАП-КАП\n4. ДАЙ ПОЛОТЕНЦЕ.\n5. СПАСИБО...\n6. ОЙ.\n7. ЧТО БЫ Я БЕЗ ТЕБЯ ДЕЛАЛ?\n8. ОЧЕНЬ СМЕШНО.\n9. ЗЕВ\n10. СПОКОЙНОЙ НОЧИ.\n11. ДО ЗАВТРА!")
                ok(Chapter.pasted.kind === "warn" && Chapter.pasted.title !== "" && Chapter.canUndoPaste, "предупреждение: " + JSON.stringify(Chapter.pasted))
                ok(Chapter.shiftNote === "На этой странице видно, что перевод съехал: фразам 9–11 достались строки из части 2.", "съехал: " + Chapter.shiftNote)
                ok(ru(1) === "ТЫ ВЕСЬ ПРОМОК." && ru(8) === "", "вставка части 2 с номерами с 1")
                ok(Chapter.message === "Принято 10 фраз — проверь предупреждение слева", "сообщение внизу: " + Chapter.message)
                Chapter.undoPaste()
                ok(ru(1) === "ПОДОЖДИ!" && ru(9) === "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!" && Chapter.shiftNote === "" && !Chapter.canUndoPaste, "отмена вставки")
                ok(Chapter.pasted.lines[0].text === "Вставка отменена: возвращено 10 фраз.", "итог отмены: " + JSON.stringify(Chapter.pasted))
                Chapter.undo()   // Ctrl+Z после «Отменить вставку» — вставка снова на месте
                ok(ru(1) === "ТЫ ВЕСЬ ПРОМОК." && Chapter.canUndoPaste, "Ctrl+Z отмены вставки")
                Chapter.undo()   // и ещё раз — вставки нет
                ok(ru(1) === "ПОДОЖДИ!" && ru(9) === "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!", "Ctrl+Z вставки")
                Chapter.redo()
                ok(ru(1) === "ТЫ ВЕСЬ ПРОМОК." && Chapter.canUndoPaste, "Ctrl+Y вставки")
                // ответ без номеров
                Chapter.pasteAnswer("просто текст")
                ok(Chapter.pasted.kind === "error" && ru(1) === "ТЫ ВЕСЬ ПРОМОК.", "ответ без номеров")
                // звуки «не трогать» — в перевод не идут
                Chapter.sfx = "skip"
                ok(Chapter.parts[0] === "Часть 1 из 2 · стр. 1–10 · 27 фраз" && Chapter.toTranslate === 36, "звуки не трогать: " + Chapter.parts[0] + " / " + Chapter.toTranslate)
                Chapter.sfx = "translate"
                ok(Chapter.save(), "запись")
                Chapter.close()
                Recent.openAt(0)
            }
            if (n === 3) {
                ok(Chapter.isOpen && ru(1) === "ТЫ ВЕСЬ ПРОМОК." && ru(7) === "ЧТО БЫ Я БЕЗ ТЕБЯ ДЕЛАЛ?" && Chapter.canUndoPaste && Chapter.part === 1, "после открытия заново: " + [Chapter.isOpen, ru(1), ru(7), Chapter.canUndoPaste, Chapter.part])
                Chapter.undoPaste()
                ok(ru(1) === "ПОДОЖДИ!" && ru(7) === "-", "«Отменить вставку» после открытия заново")
                App.devLog("Проверка шага «Перевод»" + (bad ? " [translate-bad]" : " [translate-ok]"))
                stop()
            }
            ++n
        }
        repeat: true
    }

    // Шаг «Результат»: result — как в макете Main (перевод из демо без № 12, «Старт», стр. 3, выбрана фраза 9);
    // result-check — «Старт», Ctrl+Z / Ctrl+Y одним шагом, устаревшая страница, «Перерисовать», «Стереть заново»
    Timer {
        id: devResult
        interval: 300; repeat: true
        property int n: 0
        property bool bad: false
        property int waitPages: 0
        property bool check: App.devAction === "result-check"
        function ok(c, what) { if (!c) { bad = true; App.devLog("result-check: не прошло — " + what) } }
        onTriggered: {
            if (Chapter.busy) return
            if (n === 0) {
                const answer = Chapter.devTranslateDemo(false)
                Chapter.part = 0
                Chapter.copyText(false)
                Chapter.pasteAnswer(answer)
                Chapter.step = 3
                Chapter.page = 2
                ok(Chapter.toStart === 10, "страниц для «Старт»: " + Chapter.toStart)
                ok(Chapter.start() === "", "«Старт» не начался")
                if (App.devAction === "result-running") { stop(); return }   // снимок посреди «Старт»
            } else if (n === 1) {
                const r = Chapter.pageResult
                ok(r.started && r.placed === 2 && r.waiting === 1 && !r.stale, "стр. 3 после «Старт»: " + JSON.stringify(r))
                // без умной заливки LaMa (в папке моделей проверки её нет) страницы с текстом поверх рисунка не сделаны:
                // фразы ждут чистки нейросетью, «Старт» их считает
                waitPages = Chapter.toStart
                ok(waitPages === 9 && Chapter.startNeeds() !== "", "после «Старт» без LaMa и ComfyUI должны ждать 9 стр. и чего-то не хватать: ждут "
                   + Chapter.toStart + ", не хватает «" + Chapter.startNeeds() + "»")
                ok(Chapter.releaseCount === 0, "в конце «Старт» готовые файлы не записались: осталось " + Chapter.releaseCount)
                if (!check) { Chapter.selected = 9; if (App.devAction === "result-messages") messagesPanel.show(false); stop(); return }
                ok(Chapter.start() !== "", "второй «Старт» без изменений должен отказаться")
                Chapter.undo()
                ok(!Chapter.pageResult.started && Chapter.toStart === 10, "Ctrl+Z не вернул главу как до «Старт»")
                Chapter.redo()
                ok(Chapter.pageResult.started && Chapter.toStart === waitPages, "Ctrl+Y не вернул «Старт»")
                Chapter.setTranslation(12, "ЗНАЮ. Я МИГОМ.")
                ok(Chapter.pageResult.stale && Chapter.toStart === waitPages, "перевод поменялся — страница должна устареть")
                ok(Chapter.redraw(false) === "", "«Перерисовать» не началось")
            } else if (n === 2) {
                const r = Chapter.pageResult
                ok(r.placed === 3 && r.waiting === 1 && !r.stale && Chapter.toStart === waitPages, "после «Перерисовать»: " + JSON.stringify(r))
                ok(Chapter.redraw(true) === "", "«Стереть заново» не началось")
            } else if (n === 3) {
                ok(Chapter.pageResult.placed === 3, "после «Стереть заново»")
                Chapter.undo(); Chapter.undo()
                ok(Chapter.pageResult.placed === 2 && Chapter.pageResult.stale, "Ctrl+Z «Стереть заново» и «Перерисовать» — документ как после «Старт»: "
                   + JSON.stringify(Chapter.pageResult))
                Chapter.undo()   // перевод фразы 12
                ok(!Chapter.pageResult.stale && Chapter.toStart === waitPages, "без перевода 12 страница снова как после «Старт»")
                ok(Chapter.save(), "проект не записался")
                // форматы главы: JPG, WebP без потерь, PSD с «Оригиналом» скрытым слоем, без PNG; предел веса 50 КБ
                ok(Chapter.output.png && Chapter.output.psd && !Chapter.output.jpg, "форматы по умолчанию не PNG + PSD: " + JSON.stringify(Chapter.output))
                Chapter.setOutput({ png: false, jpg: true, jpgQuality: 80, webp: true, webpLossless: true, psd: true, psdOriginal: true, limitOn: true, limitMb: 0.05 })
                ok(Chapter.releaseCount > 0, "сменили форматы — «Релиз» должен переписать страницы")
                ok(Chapter.release() === "", "«Релиз» не начался")
            } else if (n === 4) {
                const f = Chapter.readyFiles()
                ok(f.indexOf("1.jpg") >= 0 && f.indexOf("1.webp") >= 0 && f.indexOf("3.psd") >= 0, "в «Готово» нет новых форматов: " + f.join(" "))
                ok(f.filter(x => x.endsWith(".png")).length === 0, "PNG выключен, а файлы остались: " + f.join(" "))
                ok(f.indexOf("11.psd") < 0 && f.indexOf("12.psd") < 0 && f.indexOf("11.jpg") >= 0, "у страниц без текста — картинка без PSD: " + f.join(" "))
                let lim = false
                for (const l of Chapter.runLog) if (l.text.indexOf("Предел веса: качество немного упало на стр. 1 (JPG)") === 0) lim = true
                ok(lim, "нет предупреждения о пределе веса")
                ok(Chapter.releaseCount === 0, "после «Релиз» осталось: " + Chapter.releaseCount)
                // «Переделать все страницы заново» (настройки главы): все 12 стр., даже готовые
                ok(Chapter.redoAll() === "", "«Переделать все страницы заново» не началось")
            } else if (n === 5) {
                let all = false
                for (const l of Chapter.runLog) if (l.text === "«Переделать все страницы»: 12 стр. из 12 нужно сделать") all = true
                ok(all, "«Переделать все страницы заново» — не все страницы")
                App.devLog("Проверка шага «Результат»" + (bad ? " [result-bad]" : " [result-ok]"))
                stop()
            }
            ++n
        }
    }

    // Умная заливка LaMa в «Старт»: lama-check — модель на месте: фразы поверх рисунка стёрты, страницы готовы;
    // lama-ask — модели нет: «Старт» спрашивает, скачать ли (снимок окна); lama-download — «Скачать» (с адреса проверки
    // TRANSBIK_DEV_MODEL_HOSTS): «Старт» идёт сразу, страницы с текстом поверх рисунка доделываются, когда LaMa скачается
    Timer {
        id: devLama
        interval: 300; repeat: true
        property int n: 0
        property bool bad: false
        property bool sawWait: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("lama-check: не прошло — " + what) } }
        onTriggered: {
            if (n === 1 && Chapter.busy && Chapter.busyTitle.indexOf("Жду умную заливку") === 0) sawWait = true
            if (Chapter.busy || (n === 1 && Models.downloading)) return
            if (n === 0) {
                App.setSetting("clean/method", "lama")      // проверка LaMa: стирает она (по умолчанию выбран Qwen)
                Chapter.part = 0
                Chapter.copyText(false)
                Chapter.pasteAnswer(Chapter.devTranslateDemo(false))
                Chapter.step = 3
                Chapter.page = 2
                const need = App.devAction !== "lama-check"
                ok(Chapter.needsLama() === need, "нужна ли LaMa: " + Chapter.needsLama())
                ok(Models.lamaReady === !need, "LaMa на месте: " + Models.lamaReady)
                chapterScreen.startAll()
                if (App.devAction === "lama-ask") { stop(); return }
                if (App.devAction === "lama-download") {
                    ok(chapterScreen.lamaAsking(), "окно «Для чистки нужна умная заливка LaMa» не открылось")
                    chapterScreen.lamaAccept()
                    ok(Models.lamaDownloading && Chapter.busy, "после «Скачать»: качается — " + Models.lamaDownloading + ", «Старт» идёт — " + Chapter.busy)
                }
            } else if (n === 1) {
                const r = Chapter.pageResult
                ok(Models.lamaReady, "LaMa не скачалась")
                ok(r.started && r.placed === 3 && r.waiting === 0 && !r.error, "стр. 3 после «Старт» с LaMa: " + JSON.stringify(r))
                ok(Chapter.phraseResultOf(11).how === "lama", "фраза 11 (звук поверх рисунка) стёрта не LaMa: " + JSON.stringify(Chapter.phraseResultOf(11)))
                ok(Chapter.toStart === 0, "после «Старт» с LaMa осталось страниц: " + Chapter.toStart)
                ok(!Chapter.needsLama(), "после «Старт» с LaMa она всё ещё нужна")
                if (App.devAction === "lama-download")
                    ok(sawWait, "«Старт» не ждал, пока LaMa скачается")
                Chapter.view = "ready"
                Chapter.selected = 11
                App.devLog("Проверка умной заливки LaMa" + (bad ? " [lama-bad]" : " [lama-ok]"))
                stop()
            }
            ++n
        }
    }

    // Кисти шага «Результат»: brush — снимок как в макете ResultBrushes (кисть «Стереть», вопрос про LaMa);
    // brush-check — «Стереть» убирает буквы фразы 12, «Вернуть оригинал» их возвращает, Ctrl+Z / Ctrl+Y по мазку,
    // мазки переживают «Стереть заново». Модели LaMa в папке проверки нет — «Стереть» затирает по соседним точкам
    Timer {
        id: devBrush
        interval: 300; repeat: true
        property int n: 0
        property bool bad: false
        // зигзаг по тексту фразы 12 на стр. 3 («I KNOW. I'LL BE QUICK.» без перевода — остаётся в пузыре)
        readonly property var zig: [[700, 995], [1120, 995], [1120, 1023], [700, 1023], [700, 1051], [1120, 1051]]
        function ok(c, what) { if (!c) { bad = true; App.devLog("brush-check: не прошло — " + what) } }
        function dark() {          // тёмных точек на строках текста (буквы) в виде «Чистая»
            const pts = []
            for (let x = 700; x <= 1120; x += 5)
                for (const y of [1003, 1023, 1043])
                    pts.push([x, y])
            let k = 0
            for (const c of Chapter.devCleanPixels(pts))
                if (c.length === 3 && c[0] + c[1] + c[2] < 300) ++k
            return k
        }
        onTriggered: {
            if (Chapter.busy || Chapter.brushWorking || Chapter.samWorking) return
            const r = Chapter.pageResult
            if (n === 0) {
                Chapter.part = 0
                Chapter.copyText(false)
                Chapter.pasteAnswer(Chapter.devTranslateDemo(false))
                Chapter.step = 3
                Chapter.page = 2
                ok(Chapter.start() === "", "«Старт» не начался")
            } else if (n === 1) {
                ok(chapterScreen.brushCan, "после «Старт» кистью рисовать нельзя")
                Chapter.view = "clean"
                chapterScreen.setBrush("erase")
                ok(chapterScreen.brush === "erase" && Chapter.view === "ready", "кисть «Стереть» не выбралась или вид не «Готовая»: " + Chapter.view)
                ok(chapterScreen.brushAsking(), "без LaMa не предложено её скачать")
                if (App.devAction === "brush") { chapterScreen.toggleObject(); stop(); return }
                if (App.devAction === "brush-object") {
                    // модель SAM на месте: «Стереть» по объекту — рамка вокруг текста фразы 12
                    chapterScreen.brushAnswer(false)
                    chapterScreen.toggleObject()
                    ok(chapterScreen.byObject && chapterScreen.brushHint.indexOf("по объекту") > 0, "режим «По объекту» не включился")
                    devBrush.darkStart = dark()
                    ok(Models.samReady, "модели SAM нет")
                    ok(Chapter.brushObject("erase", 700, 975, 420, 96) === "" && Chapter.samWorking, "«По объекту» не начал искать контур")
                    devBrush.n = 10
                    return
                }
                chapterScreen.brushAnswer(false)
                ok(App.setting("brush/lamaAsked", false) === true, "ответ «Не сейчас» не запомнился")
                // «По объекту» без модели SAM: рамка меньше 4 × 4 — подсказка; иначе — модель начинает качаться
                ok(Chapter.brushObject("erase", 800, 1000, 3, 40) === "small", "рамка меньше 4 × 4 не отвергнута")
                ok(Chapter.brushObject("erase", 700, 975, 420, 96) === "sam" && Models.samDownloading, "без SAM модель не начала качаться")
                Models.stop()
                devBrush.darkStart = dark()
                ok(devBrush.darkStart > 10, "на странице не видно букв фразы 12: " + devBrush.darkStart)
                ok(Chapter.brushStroke("erase", 18, zig) === "", "мазок «Стереть» не принят")
            } else if (n === 2) {
                const d = dark()
                ok(r.strokes === 1 && r.brushed && d === 0, "после «Стереть»: мазков " + r.strokes + ", слой готов " + r.brushed + ", тёмных точек " + d)
                const far = Chapter.devCleanPixels([[20, 20]])[0]
                ok(far.length === 3 && far[0] > 200, "мазок задел точку вдали от себя")
                if (App.devAction === "brush-erase") { chapterScreen.brush = ""; Chapter.view = "clean"; chapterScreen.view.setZoomPercent(100); stop(); return }
                ok(Chapter.brushStroke("orig", 18, zig) === "", "мазок «Вернуть оригинал» не принят")
            } else if (n === 3) {
                const d = dark()
                ok(r.strokes === 2 && r.brushed && d === devBrush.darkStart, "после «Вернуть оригинал»: мазков " + r.strokes + ", тёмных " + d + " из " + devBrush.darkStart)
                Chapter.undo()
                ok(Chapter.pageResult.strokes === 1 && dark() === 0, "Ctrl+Z не отменил мазок")
                Chapter.redo()
                ok(Chapter.pageResult.strokes === 2 && dark() === devBrush.darkStart, "Ctrl+Y не вернул мазок")
                Chapter.undo()             // остаётся мазок «Стереть»
                ok(Chapter.redraw(true) === "", "«Стереть заново» не началось")
            } else if (n === 10) {
                // «По объекту» досчитался (тик ждёт, пока Chapter.brushWorking) — проверка на следующем шаге
            } else if (n === 4) {
                ok(r.strokes === 1 && r.brushed && dark() === 0, "мазок не пережил «Стереть заново»: мазков " + r.strokes + ", тёмных " + dark())
                Chapter.undo()             // «Стереть заново»
                Chapter.undo()             // мазок
                ok(Chapter.pageResult.strokes === 0 && dark() === devBrush.darkStart, "после отмены всего буквы не вернулись")
                chapterScreen.setBrush("erase")
                ok(!chapterScreen.brushAsking(), "про LaMa спросили второй раз")
                Chapter.view = "original"
                ok(chapterScreen.brush === "", "кисть не убралась при смене вида")
                ok(Chapter.save(), "проект не записался")
                App.devLog("Проверка кистей" + (bad ? " [brush-bad]" : " [brush-ok]"))
                stop()
            }
            else if (n === 11) {
                const d = dark()
                ok(!Chapter.samWorking && r.strokes === 1 && r.brushed, "«По объекту»: мазков " + r.strokes + ", слой готов " + r.brushed)
                ok(devBrush.darkStart > 10 && d === 0, "«Стереть» по объекту не убрал буквы: тёмных было " + devBrush.darkStart + ", стало " + d)
                // контур пузыря (вне рамки) не задет
                const edge = Chapter.devCleanPixels([[908, 1101 + 77 - 2], [1180 - 3, 1023]])
                ok(edge[0][0] + edge[0][1] + edge[0][2] < 300 || edge[1][0] + edge[1][1] + edge[1][2] < 300, "«По объекту» задел контур пузыря")
                Chapter.view = "clean"
                chapterScreen.view.setZoomPercent(100)
                App.devLog("Проверка «По объекту»" + (bad ? " [object-bad]" : " [object-ok]"))
                stop()
            }
            ++n
        }
        property int darkStart: 0
    }

    // Qwen в «Старт» — через поддельный ComfyUI (tools/fake_comfy.py, адрес — в TRANSBIK_DEV_COMFY_URL):
    // qwen-check — фразы поверх рисунка стёрты Qwen, виден кусок с шагом, общие листы, «Стереть заново» берёт запомненные
    // куски; qwen-running — снимок посреди работы (макет ResultRunning); qwen-reject — ComfyUI не принял задание
    Timer {
        id: devQwen
        interval: 200; repeat: true
        property int n: 0
        property bool bad: false
        property bool sawPiece: false
        property bool sawStep: false
        property bool sawUnpack: false
        property int warmWait: 0
        function ok(c, what) { if (!c) { bad = true; App.devLog("qwen-check: не прошло — " + what) } }
        onTriggered: {
            if (Chapter.busy) {
                if (Chapter.qwenPiece.label !== undefined) sawPiece = true
                if (Chapter.busyTitle.indexOf("шаг ") >= 0) sawStep = true
                // qwen-close: Qwen считает — закрыть программу («Закрыть и остановить»): задание в ComfyUI прерывается
                if (App.devAction === "qwen-close" && sawStep && n < 50) {
                    n = 50
                    win.close()
                    ok(closeBusy.visible, "не спросили, закрывать ли во время работы")
                    App.devLog("Закрываю программу посреди Qwen" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                    closeBusy.closeAndStop()
                }
                return
            }
            if (n === 40) {
                // qwen-warm: перевод вставлен, «Старт» не нажат — Qwen загружается заранее, внизу видно
                if (App.devAction === "qwen-warm") {
                    if (Chapter.warm !== "ready") return
                    ok(statusBar.text === "Qwen уже загружен — «Старт» начнёт сразу", "внизу не то: " + statusBar.text)
                } else {
                    // qwen-warm-stop: прогрев идёт — «Старт» прерывает его
                    if (Chapter.warm !== "warming") return
                    if (++warmWait < 5) return
                    ok(statusBar.text === "Qwen загружается заранее…", "внизу не то: " + statusBar.text)
                }
                ok(Chapter.start() === "", "«Старт» не начался")
                ok(Chapter.warm !== "warming", "прогрев не прервался")
                n = 41
                return
            }
            if (n === 41) {
                const r = Chapter.pageResult
                ok(r.started && r.placed === 3 && r.waiting === 0 && !r.error, "стр. 3 после «Старт»: " + JSON.stringify(r))
                App.devLog("Проверка прогрева Qwen" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                stop()
                return
            }
            if (n >= 20 && n < 30) {
                // qwen-install: ждём установку (распаковка настоящего архива — минуты)
                if (Models.title.indexOf("Распаковываю ComfyUI · ") === 0) sawUnpack = true
                if (Models.qwenDownloading) return
                const st = Models.comfy
                ok(sawUnpack, "не видно хода распаковки")
                ok(st.installed && st.version === "0.49.0", "ComfyUI не поставился: " + JSON.stringify({ i: st.installed, v: st.version }))
                ok(st.modelsReady && st.current === "std", "модель «Стандарт» не готова или не выбрана: " + JSON.stringify({ r: st.modelsReady, c: st.current }))
                ok(Chapter.pageResult.waiting === 1, "пока ставилось, фраза поверх рисунка должна ждать: " + JSON.stringify(Chapter.pageResult))
                ok(Chapter.cleanerLabel === "Qwen · Обычно" && Chapter.startNeeds() === "", "после установки чистка не Qwen: " + Chapter.cleanerLabel)
                ok(Chapter.toStart > 0, "ждавшие страницы не считаются для «Старт»")
                App.devLog("Проверка установки Qwen" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                stop()
                return
            }
            const r = Chapter.pageResult
            if (n === 0) {
                // qwen-own — свой ComfyUI из папки программы, без адреса; qwen-ask/nvidia/install — ComfyUI нет
                if (["qwen-own", "qwen-ask", "qwen-nvidia", "qwen-install"].indexOf(App.devAction) < 0)
                    App.setSetting("comfy/url", App.env("TRANSBIK_DEV_COMFY_URL"))
                if (App.env("TRANSBIK_DEV_MODEL_URL") !== "") App.setSetting("model/url", App.env("TRANSBIK_DEV_MODEL_URL"))
                // qwen-install: распакован ComfyUI для Windows — его Python здесь не запустить, прогрев не нужен
                if (App.devAction === "qwen-install") App.setSetting("comfy/prewarm", false)
                Chapter.part = 0
                Chapter.copyText(false)
                Chapter.pasteAnswer(Chapter.devTranslateDemo(false))
                Chapter.step = 3
                Chapter.page = 2
                if (App.devAction === "qwen-ask" || App.devAction === "qwen-nvidia" || App.devAction === "qwen-install") {
                    // Qwen выбран, ComfyUI и LaMa нет: перед «Старт» — окно (нет NVIDIA — про NVIDIA)
                    const want = App.devAction === "qwen-nvidia" ? "nvidia" : "comfy"
                    ok(Chapter.startNeeds() === want, "перед «Старт» не хватает не того: " + Chapter.startNeeds())
                    chapterScreen.startAll()
                    ok(chapterScreen.comfyAsking() === want, "окно не то: " + chapterScreen.comfyAsking())
                    if (App.devAction !== "qwen-install") { stop(); return }
                    chapterScreen.comfyAccept()        // «Скачать»: ставится ComfyUI и «Стандарт», «Старт» идёт сразу
                    ok(Models.qwenDownloading && Chapter.busy, "после «Скачать»: ставится — " + Models.qwenDownloading + ", «Старт» идёт — " + Chapter.busy)
                    n = 20
                    return
                }
                if (App.devAction === "qwen-warm" || App.devAction === "qwen-warm-stop") { n = 40; return }
                ok(Chapter.cleanerLabel === "Qwen · Обычно", "чистка не Qwen: " + Chapter.cleanerLabel)
                ok(!Chapter.needsLama(), "с Qwen спрашивают про LaMa")
                ok(Chapter.start() === "", "«Старт» не начался")
                if (App.devAction === "qwen-running") { Chapter.page = 0; stop(); return }   // стр. 1: её кусок Qwen стирает отдельно
            } else if (n === 1) {
                if (App.devAction === "qwen-own") {
                    // программа сама запустила свой ComfyUI; файлы модели — пустые (разреженные, нужного размера): ComfyUI принял
                    // граф, нашёл модели в папке программы и упал, только когда стал их читать
                    ok(r.error.indexOf("Qwen: Ошибка в ComfyUI: ") === 0 && r.error.indexOf("Loader: ") > 0, "ошибка не та: " + r.error)
                    App.devLog("Проверка своего ComfyUI" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                    stop(); return
                }
                if (App.devAction === "qwen-reject") {
                    ok(r.error.indexOf("Qwen: ComfyUI не принял задание: Prompt outputs failed validation") === 0, "ошибка не та: " + r.error)
                    ok(r.waiting === 1, "фраза поверх рисунка должна ждать: " + JSON.stringify(r))
                    App.devLog("Проверка Qwen (не принял)" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                    stop(); return
                }
                ok(r.started && r.placed === 3 && r.waiting === 0 && !r.error, "стр. 3 после «Старт» с Qwen: " + JSON.stringify(r))
                ok(Chapter.phraseResultOf(11).how === "qwen", "фраза 11 стёрта не Qwen: " + JSON.stringify(Chapter.phraseResultOf(11)))
                ok(Chapter.toStart === 0, "после «Старт» осталось страниц: " + Chapter.toStart)
                ok(sawPiece && sawStep, "не видно куска на странице или шага Qwen: кусок " + sawPiece + ", шаг " + sawStep)
                let sheet = false
                for (const l of Chapter.runLog) if (l.text.indexOf("Qwen: лист 1 из") === 0) sheet = true
                ok(sheet, "общих листов не было")
                // модель в LM Studio выгружена перед Qwen (поддельная LM Studio — TRANSBIK_DEV_MODEL_URL)
                let lm = false
                for (const l of Chapter.runLog) if (l.text === "Выгрузил модель из LM Studio, чтобы хватило памяти для Qwen: qwen3-14b") lm = true
                ok(lm || App.env("TRANSBIK_DEV_MODEL_URL") === "", "в ходе работы нет «Выгрузил модель из LM Studio»")
                sawPiece = false; sawStep = false
                ok(Chapter.redraw(true) === "", "«Стереть заново» не началось")
            } else if (n === 2) {
                ok(!sawStep, "«Стереть заново» снова звал Qwen вместо запомненных кусков")
                ok(r.placed === 3 && r.waiting === 0 && Chapter.phraseResultOf(11).how === "qwen", "после «Стереть заново»: " + JSON.stringify(r))
                Chapter.view = "ready"
                Chapter.selected = 11
                App.devLog("Проверка Qwen" + (bad ? " [qwen-bad]" : " [qwen-ok]"))
                stop()
            }
            ++n
        }
    }

    // Замер скорости (--dev-action speed=ПАПКА; сравнение со старым Transbik — tools/old_start_speed.py): поиск текста
    // на всей главе, «Старт» с умной заливкой LaMa (в конце пишет готовые файлы PNG и PSD). Перевод — «Перевод фразы N»
    // --dev-action speedqwen=ПАПКА — то же, но «Старт» с Qwen
    Timer {
        id: devSpeed
        interval: 100; repeat: true
        property int n: 0
        property real t0: 0
        property real findS: 0
        onTriggered: {
            if (Chapter.busy || Models.downloading) return
            if (n === 0) {
                App.setSetting("clean/method", App.devAction.startsWith("speedqwen") ? "qwen" : "lama")
                t0 = Date.now()
                const err = Chapter.findText(false)
                if (err !== "") { App.devLog("speed: поиск не начался — " + err); Qt.quit(); return }
                n = 1
                return
            }
            if (n === 1) {
                if (Chapter.searchedPages < Chapter.pageCount) return
                findS = (Date.now() - t0) / 1000
                let lines = []
                for (let k = 1; k <= Chapter.phraseCount; ++k) lines.push(k + ". Перевод фразы " + k)
                for (let p = 0; p < Chapter.parts.length; ++p) { Chapter.part = p; Chapter.copyText(false); Chapter.pasteAnswer(lines.join("\n")) }
                Chapter.step = 3
                t0 = Date.now()
                const err = Chapter.start()
                if (err !== "") { App.devLog("speed: «Старт» не начался — " + err); Qt.quit(); return }
                n = 2
                return
            }
            // «Старт» кончился; в конце он сам пишет готовые файлы — ждём и их
            if (Chapter.releaseCount > 0) return
            App.devLog("speed: " + JSON.stringify({ pages: Chapter.pageCount, phrases: Chapter.phraseCount, findS: findS,
                                                   startS: (Date.now() - t0) / 1000, files: Chapter.readyFiles().length }))
            stop()
            Qt.quit()
        }
    }

    // «Собрать zip» (меню у «Релиз»): zip-menu — снимок меню с подменю форматов; zip-check — форматы PNG, JPG, PSD,
    // «Старт» записал готовые файлы — zip JPG («(JPG).zip»); правка перевода — «Сначала сделать «Релиз»?» → «Релиз и zip»
    Timer {
        id: devZip
        interval: 300; repeat: true
        property int n: 0
        property bool bad: false
        property var got: []
        function ok(c, what) { if (!c) { bad = true; App.devLog("zip-check: не прошло — " + what) } }
        onTriggered: {
            if (Chapter.busy) return
            if (n === 0) {
                Chapter.setOutput({ png: true, jpg: true, psd: true })
                Chapter.part = 0
                Chapter.copyText(false)
                Chapter.pasteAnswer(Chapter.devTranslateDemo(false))
                Chapter.step = 3
                Chapter.page = 2
                ok(Chapter.start() === "", "«Старт» не начался")
            } else if (n === 1) {
                ok(JSON.stringify(Chapter.zipFormats()) === '["png","jpg","psd"]', "форматы для zip: " + JSON.stringify(Chapter.zipFormats()))
                if (App.devAction === "zip-menu") { titleBar.openReleaseMenu(true); stop(); return }
                ok(Chapter.releaseCount === 0, "после «Старт» не всё записано")
                win.zip("jpg")
                ok(!zipAsk.visible, "всё записано — спрашивать не нужно")
            } else if (n === 2) {
                ok(got.length === 1 && got[0].indexOf("Собран «Глава 12 · Дождь (JPG).zip» — 12 стр., ") === 0, "zip JPG: " + JSON.stringify(got))
                ok(zipToast.visible && zipToast.text === got[0], "нет всплывающего «Собран …»")
                Chapter.setTranslation(12, "ЗНАЮ. Я МИГОМ.")
                ok(Chapter.redraw(false) === "", "«Перерисовать» не началось")
            } else if (n === 3) {
                ok(Chapter.releaseCount === 1, "после правки незаписанных страниц: " + Chapter.releaseCount)
                win.zip("png")
                ok(zipAsk.visible && zipAsk.count === 1, "не спросили «Сначала сделать «Релиз»?»")
                zipAsk.releaseFirst(zipAsk.ext); zipAsk.close()
            } else if (n === 4) {
                ok(got.length === 2 && got[1].indexOf("Собран «Глава 12 · Дождь (PNG).zip» — 12 стр., ") === 0, "«Релиз и zip»: " + JSON.stringify(got))
                ok(Chapter.releaseCount === 0, "«Релиз и zip» не записал страницу")
                App.devLog("Проверка zip" + (bad ? " [zip-bad]" : " [zip-ok]"))
                stop()
            }
            ++n
        }
    }

    Connections { target: Chapter; enabled: devZip.running; function onZipFinished(ok, text) { devZip.got = devZip.got.concat([text]) } }

    // Окно «Новая глава» (форматы готовых файлов): new-chapter — снимок (предел веса включён, оценка показана);
    // new-chapter-check — выбор JPG и предела, «Дальше» — форматы у главы и запомнены; следующая новая глава
    // предлагает прошлый выбор; «Отмена» — глава с прошлым выбором
    Timer {
        id: devNewChapter
        interval: 200; repeat: true
        property int n: 0
        property bool bad: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("new-chapter: не прошло — " + what) } }
        onTriggered: {
            const d = chapterScreen.newChapterDialog()
            if (n === 0) {
                if (!d.visible) return
                ok(d.o.png && d.o.psd && !d.o.jpg && !d.o.webp, "по умолчанию не PNG + PSD: " + JSON.stringify(d.o))
                d.set("limitOn", true)
                d.set("limitMb", 0.1)
                if (App.devAction === "new-chapter") { stop(); return }
                d.set("jpg", true)
                d.set("psd", false)
                n = 1
                return
            }
            if (n === 1) {
                if (d.est.total === undefined) return
                ok(d.est.total === Chapter.pageCount && d.est.slight + d.est.strong > 0, "оценка предела 0,1 МБ: " + JSON.stringify(d.est))
                d.accept()
                const o = Chapter.output
                ok(!d.visible && o.png && o.jpg && !o.psd && o.limitOn && Math.abs(o.limitMb - 0.1) < 1e-6, "форматы главы после «Дальше»: " + JSON.stringify(o))
                ok(App.setting("output/jpg", false) === true && App.setting("output/psd", true) === false, "выбор не запомнился для новых глав")
                ok(!Chapter.askFormats, "окно ещё должно было бы спрашивать")
                Recent.openAt(1)
                n = 2
                return
            }
            if (n === 2) {
                if (!d.visible) return
                ok(d.o.jpg && !d.o.psd && d.o.limitOn, "следующая новая глава не предлагает прошлый выбор: " + JSON.stringify(d.o))
                d.set("webp", true)
                d.cancel()
                ok(Chapter.output.jpg && !Chapter.output.webp, "«Отмена» — глава с прошлым выбором: " + JSON.stringify(Chapter.output))
                App.devLog("Проверка окна «Новая глава»" + (bad ? " [new-chapter-bad]" : " [new-chapter-ok]"))
                stop()
            }
        }
    }

    // Проверка настроек «ComfyUI и Qwen» (TRANSBIK_DEV_OWNDIR — папка с файлами для проверки, см. ui_check.sh):
    // settings-comfy-pick — своё окно выбора файла модели (снимок); settings-comfy-own — «Взять модели у другого
    // ComfyUI…», «Свой workflow…» (годный и негодные), «Указать свою модель…» (взята, выбрана, «Убрать»)
    Timer {
        id: devComfySet
        interval: 200; repeat: true
        property int n: 0
        property bool bad: false
        function ok(c, what) { if (!c) { bad = true; App.devLog("comfy-set: не прошло — " + what) } }
        function own() { for (const t of Models.comfy.tiers) if (t.key === "custom") return t; return null }
        function std() { for (const t of Models.comfy.tiers) if (t.key === "std") return t; return null }
        onTriggered: {
            const dir = App.env("TRANSBIK_DEV_OWNDIR")
            const sp = settingsWindow.picker
            if (n === 0) {
                if (App.devAction === "settings-comfy-pick") {
                    App.setSetting("picker/comfy", dir)
                    sp.ask("Своя модель Qwen", "file", ["safetensors", "gguf"], "Взять модель", "picker/comfy", (f) => {})
                    stop(); return
                }
                let m = Models.addOtherComfy(dir + "/empty")
                ok(m.indexOf("нет моделей ComfyUI") >= 0, "пустая папка: " + m)
                m = Models.addOtherComfy(dir + "/OtherComfy")
                ok(m.indexOf("Нашлись модели: «Стандарт»") === 0, "другой ComfyUI: " + m)
                ok(std().legacy === true && !std().ready, "«Стандарт» у другого ComfyUI — не «Взять»: " + JSON.stringify(std()))
                m = Models.setWorkflow(dir + "/ui_workflow.json")
                ok(m.indexOf("Export (API)") >= 0, "обычный workflow: " + m)
                m = Models.setWorkflow(dir + "/other_api.json")
                ok(m.indexOf("нет узлов") >= 0, "чужой workflow: " + m)
                m = Models.setWorkflow(dir + "/broken.json")
                ok(m.indexOf("не читается") >= 0, "битый файл: " + m)
                ok(Models.comfy.workflow === "", "негодный workflow взят")
                m = Models.setWorkflow(dir + "/my_qwen_api.json")
                ok(m === "" && Models.comfy.workflow === "my_qwen_api.json", "свой workflow не взят: " + m)
                Models.useOwnModel(dir + "/my_qwen_q6.gguf")
                ok(Models.qwenDownloading, "своя модель не берётся")
            } else if (n === 1 || n === 3) {
                if (Models.qwenDownloading) return
                const o = own()
                ok(o && o.current && o.ready && o["for"] === "my_qwen_q6.gguf", "своя модель не готова или не выбрана: " + JSON.stringify(o))
                ok(Models.comfy.current === "" && Models.comfy.modelsReady && Models.comfy.gguf, "выбрана не своя: " + JSON.stringify({ c: Models.comfy.current, r: Models.comfy.modelsReady }))
                ok(App.setting("comfy/clip", "") === "qwen3vl_8b_int8_convrot.safetensors", "текстовая модель не от «Стандарта»: " + App.setting("comfy/clip", ""))
                if (n === 3) {
                    App.devLog("Проверка настроек ComfyUI" + (bad ? " [comfy-bad]" : " [comfy-ok]"))
                    stop(); return
                }
                ok(Models.removeTier("custom") === "", "выбранную свою модель убрали")
                Models.selectTier("std")
                const m = Models.removeTier("custom")
                ok(m.indexOf("Своя модель убрана из списка") === 0 && own() === null, "своя модель не убралась: " + m)
                Models.useOwnModel(dir + "/my_qwen_q6.gguf")
            }
            ++n
        }
    }

    // «Собрать zip»: есть незаписанные страницы — сначала спросить
    function zip(ext) { if (Chapter.releaseCount > 0) zipAsk.open(ext, Chapter.releaseCount); else zipNow(ext, false) }
    function zipNow(ext, releaseFirst) {
        const err = releaseFirst ? Chapter.releaseAndZip(ext) : Chapter.buildZip(ext)
        if (err.length > 0) Chapter.showMessage(err)
    }

    Component.onCompleted: {
        App.windowReady()
        const eq = App.devAction.indexOf("=")
        if (eq > 0) { Recent.openFolder(App.devAction.substring(eq + 1)); if (App.devAction.startsWith("framecheck")) { devFrames.start(); return }
            if (App.devAction.startsWith("speed")) { win.screen = "chapter"; devSpeed.start(); return }
            if (App.devAction.startsWith("find")) devFind.start(); return }
        // проверка резкости — на страницах без текста («Глава 11»): мелкие буквы в пузырях «Главы 12» меняют её мерку
        if (App.devAction !== "" && App.devAction !== "none" && Recent.count > 0) Recent.openAt(App.devAction.startsWith("sharp-check") && Recent.count > 1 ? 1 : 0)
        if (["chapter", "zoom", "tab", "full", "parked", "winstates", "layers", "layers-check", "layers-check-panels", "sharp-check", "sharp-check-panels", "translate", "translate-warn", "translate-table", "translate-check", "translate-spell", "translate-spell-check", "translate-model", "translate-model-check", "translate-find", "translate-find-check", "settings", "settings-view", "settings-translate", "settings-keep", "settings-clean", "result", "result-check", "result-running", "result-messages", "lama-check", "lama-ask", "lama-download", "brush", "brush-check", "brush-erase", "brush-object", "qwen-check", "qwen-running", "qwen-reject", "qwen-own", "qwen-ask", "qwen-nvidia", "qwen-install", "qwen-warm", "qwen-warm-stop", "qwen-close", "settings-comfy", "settings-output", "settings-chapter", "new-chapter", "new-chapter-check", "zip-menu", "zip-check"].indexOf(App.devAction) < 0) win.screen = "start"
        if (App.devAction === "zoom") devTimer.start()
        // снимки «Готовые файлы» и «Открытая глава»: предел веса включён — видна оценка по страницам главы
        if (App.devAction === "settings-output") { App.setSetting("output/limitOn", true); App.setSetting("output/limitMb", 0.1); App.setSetting("output/jpg", true) }
        if (App.devAction === "settings-chapter") Chapter.setOutput({ limitOn: true, limitMb: 0.1, jpg: true })
        if (App.devAction.startsWith("settings")) {
            settingsWindow.openSection(App.devAction === "settings-view" ? "view" : App.devAction === "settings-translate" ? "translate"
                                       : App.devAction === "settings-clean" ? "clean" : App.devAction.startsWith("settings-comfy") ? "comfy"
                                       : App.devAction === "settings-output" ? "output" : App.devAction === "settings-chapter" ? "chapter" : "save")
            if (App.devAction !== "settings-keep") { settingsWindow.width = 1440; settingsWindow.height = 900 }
        }
        if (App.devAction.startsWith("result")) devResult.start()
        if (App.devAction.startsWith("lama-")) devLama.start()
        if (App.devAction.startsWith("qwen-")) devQwen.start()
        if (App.devAction === "settings-comfy-own" || App.devAction === "settings-comfy-pick") devComfySet.start()
        if (App.devAction.startsWith("new-chapter")) devNewChapter.start()
        if (App.devAction === "zip-menu" || App.devAction === "zip-check") devZip.start()
        if (App.devAction.startsWith("brush")) devBrush.start()
        if (App.devAction.startsWith("translate-model")) devModel.start()
        else if (App.devAction.startsWith("translate")) devTranslate.start()
        if (App.devAction === "winstates") devStates.start()
        if (App.devAction === "maxstart") devMaxStart.start()
        if (App.devAction === "sharp-check" || App.devAction === "sharp-check-panels") devSharp.start()
        if (App.devAction === "layers" || App.devAction === "layers-check" || App.devAction === "layers-check-panels") devLayers.start()
        if (App.devAction === "parked") settingsWindow.park()
        if (App.devAction === "tab") chapterScreen.panelsHidden = true
        if (App.devAction === "full") { win.toggleFullScreen(); chapterScreen.panelsHidden = true }
        if (App.devAction === "picker") picker.open()
        if (App.devAction === "undo") undoToast.show("«" + Recent.remove(2) + "» убрана из списка. Папка на месте.")
        if (App.devAction === "nopics") openError.show("В папке нет картинок", "/x/Видео")
    }
}
