import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Шаг «Перевод», слева: через ChatGPT — 1) скопировать текст части с инструкцией, 2) вставить ответ;
// моделью — связь с моделью, «Перевести моделью» частями около 30 фраз, что с какой частью, «Отменить вставку».
Rectangle {
    id: root
    width: 330
    color: Theme.panel
    clip: true
    readonly property var res: Chapter.pasted
    readonly property bool warn: res.kind === "warn"
    property alias answer: answerEdit.text
    property bool table: false   // открыта таблица всех фраз главы
    readonly property bool byModel: Chapter.method === "model"
    signal openSettings()        // «Настройки модели…»
    // вкладку «Моделью» открыли — связь проверяется сама (решение Дмитрия 17 декабря)
    readonly property bool modelShown: visible && byModel
    onModelShownChanged: if (modelShown && Chapter.modelState.status !== "checking") Chapter.checkModel()
    Connections {
        target: App
        function onSettingChanged(key) { if (root.modelShown && key.startsWith("model/")) Chapter.checkModel() }
    }


    Column {
        x: 16; y: 14; width: parent.width - 32
        spacing: 14

        Item {
            width: parent.width; height: mode.height
            TText { anchors.verticalCenter: parent.verticalCenter; text: "Перевод"; size: 14; w: 700 }
            Segmented {
                id: mode
                anchors.right: parent.right
                itemHeight: 24
                items: [{ text: "Через ChatGPT", value: "chatgpt" }, { text: "Моделью", value: "model" }]
                value: Chapter.method
                onPicked: (v) => { if (!Chapter.busy) Chapter.method = v }
            }
        }

      Column {
        visible: !root.byModel
        width: parent.width
        spacing: 14
        TText { topPadding: 4; text: "1 · ОТПРАВЬ В CHATGPT"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
        TSelect {
            id: partSel
            width: parent.width
            weight: 600; indicatorRight: 10
            model: Chapter.parts
            enabled: Chapter.parts.length > 0
            displayText: Chapter.parts.length > 0 ? currentText : "Нет фраз для перевода"
            currentIndex: Math.min(Chapter.part, Chapter.parts.length - 1)
            onActivated: (i) => Chapter.part = i
        }
        TButton {
            width: parent.width; h: 36
            kind: "primary"; icon: Icons.copy; iconSize: 15
            text: "Скопировать текст"
            on: Chapter.parts.length > 0
            onClicked: Chapter.copyText(false)
        }
        Flow {
            width: parent.width
            spacing: 8
            TButton { text: "Только без перевода"; on: Chapter.untranslated > 0; onClicked: Chapter.copyText(true) }
            TButton { text: "Картинки с номерами"; icon: Icons.folder; onClicked: Chapter.showNumbered() }
        }
        TText {
            visible: !root.warn && !root.table   // как в макете: при предупреждении и в таблице подсказки нет
            width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
            lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
            text: "Текст уже с инструкцией. Картинки с номерами перетащи в ChatGPT вместе с ним."
        }

        TText { topPadding: 4; text: "2 · ВСТАВЬ ОТВЕТ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
        Rectangle {
            width: parent.width; height: 150; radius: 8
            color: Theme.deep
            border.width: answerEdit.activeFocus ? 1.5 : 0; border.color: Theme.acc
            ScrollView {
                id: answerScroll
                anchors.fill: parent
                anchors.topMargin: 2; anchors.bottomMargin: 2
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                TextArea {
                    id: answerEdit
                    leftPadding: 12; rightPadding: 12; topPadding: 8; bottomPadding: 8
                    wrapMode: TextEdit.Wrap
                    font.family: Theme.font; font.pixelSize: 13
                    // строки по 20 точек, как в макете
                    onTextChanged: App.setLineHeight(textDocument, 20)
                    Component.onCompleted: App.setLineHeight(textDocument, 20)
                    color: Theme.text; selectionColor: "#734d94ff"; selectedTextColor: Theme.text
                    background: null
                    selectByMouse: true
                    // Ctrl+Enter — «Принять перевод»
                    Keys.onPressed: (e) => { if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) { root.accept(); e.accepted = true } }
                }
            }
        }
        Row {
            spacing: 8
            TButton {
                kind: root.warn ? "normal" : "primary"
                text: "Принять перевод"
                on: answerEdit.text.trim().length > 0 && !Chapter.busy
                onClicked: root.accept()
            }
            TButton {
                kind: root.warn ? "primary" : "normal"
                icon: root.warn ? Icons.undo : ""; iconSize: 14; iconStroke: 2
                text: "Отменить вставку"
                on: Chapter.canUndoPaste
                onClicked: Chapter.undoPaste()
            }
        }

        ResultCard { res: root.res; visible: root.res.kind !== undefined && root.res.from !== "model" }
      }
    }

    // Итог вставки и перевода моделью: зелёный — всё хорошо; жёлтый — проверь; красный — не вышло
    component ResultCard: Rectangle {
            id: card
            property var res: ({})
            readonly property bool warn: res.kind === "warn"
            // «№ 12» в итоге — жёлтым; остальное — как есть
            function styled(t) {
                return t.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                        .replace(/&lt;w&gt;/g, "<font color='" + Theme.warn + "'>").replace(/&lt;\/w&gt;/g, "</font>")
            }
            width: parent.width
            height: cardCol.implicitHeight + (card.warn ? 24 : 20)
            radius: 8
            color: card.res.kind === "warn" ? "#1af0b429" : card.res.kind === "error" ? "#1af2555a" : "#1a3ecf8e"
            border.width: card.warn ? 1 : 0; border.color: "#59f0b429"
            Column {
                id: cardCol
                x: 12; y: card.warn ? 12 : 10; width: parent.width - 24
                spacing: 8
                Row {
                    visible: card.warn && card.res.title.length > 0
                    width: parent.width; spacing: 8
                    Icon { y: 1; path: Icons.warn; size: 15; stroke: 2; color: Theme.warn }
                    TText { width: parent.width - 23; text: card.res.title || ""; size: 12; w: 700; color: Theme.warn; wrapMode: Text.WordWrap
                        lineHeight: Math.round(1.45 * 12); lineHeightMode: Text.FixedHeight }
                }
                Repeater {
                    model: card.res.lines || []
                    Row {
                        id: ln
                        required property var modelData
                        required property int index
                        // у зелёного и красного итога значок слева от первой строки
                        readonly property bool mark: !card.warn && index === 0
                        width: cardCol.width; spacing: 10
                        Icon { visible: ln.mark; y: 1; path: card.res.kind === "error" ? Icons.warn : Icons.check; size: 15; stroke: 2.2
                            color: card.res.kind === "error" ? Theme.err : Theme.ok }
                        TText {
                            width: parent.width - (ln.mark ? 25 : 0)
                            text: card.styled(ln.modelData.text); textFormat: Text.StyledText
                            size: 12; color: ln.modelData.dim ? Theme.dim : Theme.text; wrapMode: Text.WordWrap
                            lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                        }
                    }
                }
            }
    }

    // ---------------- Моделью ----------------
    Flickable {
        visible: root.byModel
        x: 16; y: 14 + 24 + 14; width: parent.width - 32
        height: undoRow.y - y - 12
        contentHeight: modelCol.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
        Column {
            id: modelCol
            width: parent.width
            spacing: 14
            // связь с моделью
            Rectangle {
                width: parent.width; height: svc.implicitHeight + 24; radius: 10; color: Theme.raised
                Column {
                    id: svc
                    x: 12; y: 12; width: parent.width - 24
                    spacing: 8
                    readonly property var st: Chapter.modelState
                    Item {
                        width: parent.width; height: 18
                        TText { anchors.verticalCenter: parent.verticalCenter; text: svc.st.name || "Модель"; w: 600 }
                        Row {
                            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                            Spinner { visible: svc.st.status === "checking"; anchors.verticalCenter: parent.verticalCenter; size: 10 }
                            Rectangle { visible: svc.st.status === "ok" || svc.st.status === "error"; anchors.verticalCenter: parent.verticalCenter
                                width: 6; height: 6; radius: 3; color: svc.st.status === "ok" ? Theme.ok : Theme.err }
                            TText { anchors.verticalCenter: parent.verticalCenter; size: 12
                                text: svc.st.status === "ok" ? "отвечает" : svc.st.status === "error" ? "не отвечает" : svc.st.status === "checking" ? "проверяю…" : "не проверено"
                                color: svc.st.status === "ok" ? Theme.ok : svc.st.status === "error" ? Theme.err : Theme.faint }
                        }
                    }
                    TText { width: parent.width; text: svc.st.line || ""; size: 12; color: Theme.faint; wrapMode: Text.Wrap
                        lineHeight: 18; lineHeightMode: Text.FixedHeight }
                    Row {
                        spacing: 8
                        TButton { text: "Проверить"; icon: Icons.check; on: svc.st.status !== "checking"; onClicked: Chapter.checkModel() }
                        TButton { text: "Настройки модели…"; onClicked: root.openSettings() }
                    }
                }
            }
            TText { topPadding: 4; text: "ПЕРЕВЕСТИ МОДЕЛЬЮ"; size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.66 }
            TButton {
                visible: !Chapter.modelRunning
                width: parent.width; h: 36
                kind: "primary"
                text: "Перевести моделью"
                on: Chapter.modelTodo > 0 && !Chapter.busy
                onClicked: { const e = Chapter.translateModel(); if (e.length > 0) root.message(e) }
            }
            // идёт перевод — кнопка погашена, с кружком
            Rectangle {
                visible: Chapter.modelRunning
                width: parent.width; height: 36; radius: 8; color: Theme.raised; opacity: 0.7
                Row {
                    anchors.centerIn: parent; spacing: 8
                    Spinner { anchors.verticalCenter: parent.verticalCenter; size: 13 }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Перевожу…"; w: 600; color: Theme.faint }
                }
            }
            TText {
                readonly property int phrases: Chapter.modelParts.reduce((a, p) => a + p.count, 0)
                readonly property int pages: Chapter.modelParts.reduce((a, p) => a + p.pages, 0)
                width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                lineHeight: 18; lineHeightMode: Text.FixedHeight
                text: Chapter.modelParts.length === 0 ? "Фраз без перевода нет — всё переведено."
                    : "Берёт фразы без перевода — " + phrases + " на " + pages + " стр. — частями около 30 фраз; фразы одной страницы всегда в одной части. Модели уходит только текст, без картинок."
            }
            Column {
                width: parent.width; spacing: 6
                Repeater {
                    model: Chapter.modelParts
                    Rectangle {
                        id: part
                        required property var modelData
                        readonly property string st: modelData.state
                        width: modelCol.width; height: 52; radius: 8
                        color: st === "work" ? Theme.raised : "transparent"
                        border.width: st === "work" ? 0 : 1; border.color: Theme.line
                        Row {
                            x: 12; anchors.verticalCenter: parent.verticalCenter; spacing: 10
                            Item {
                                visible: part.st === "work" || part.st === "done" || part.st === "error"
                                width: 14; height: 14; anchors.verticalCenter: parent.verticalCenter
                                Spinner { visible: part.st === "work"; anchors.centerIn: parent; size: 12 }
                                Icon { visible: part.st === "done"; anchors.centerIn: parent; path: Icons.check; size: 14; stroke: 2; color: Theme.ok }
                                Icon { visible: part.st === "error"; anchors.centerIn: parent; path: Icons.warn; size: 14; stroke: 2; color: Theme.err }
                            }
                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                TText { text: part.modelData.title; w: 600 }
                                TText { text: part.modelData.sub; size: 12; color: Theme.faint }
                            }
                        }
                        TText {
                            anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; size: 12
                            text: ({ done: "готово", work: "модель думает…", wait: "ждёт", error: "ошибка" })[part.st] || ""
                            color: part.st === "done" ? Theme.ok : part.st === "error" ? Theme.err : part.st === "work" ? Theme.dim : Theme.faint
                        }
                    }
                }
            }
            TText {
                width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
                lineHeight: 18; lineHeightMode: Text.FixedHeight
                text: "Перевод сохраняется после каждой части. Пропущенные номера программа спросит ещё раз вместе с их страницей."
            }
            ResultCard { res: root.res; visible: root.res.kind !== undefined && root.res.from === "model" && !Chapter.modelRunning }
        }
    }
    Row {
        id: undoRow
        visible: root.byModel
        x: 16; y: parent.height - 14 - height; width: parent.width - 32
        spacing: 8
        TButton { id: undoBtn; text: "Отменить вставку"; on: Chapter.canUndoPaste; onClicked: Chapter.undoPaste() }
        TText { anchors.verticalCenter: parent.verticalCenter; width: parent.width - undoBtn.width - 8; text: "вернёт перевод, каким он был до модели"
            size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 17; lineHeightMode: Text.FixedHeight }
    }
    signal message(string text)

    function accept() {
        if (answerEdit.text.trim().length === 0 || Chapter.busy)
            return
        Chapter.pasteAnswer(answerEdit.text)
    }
}
