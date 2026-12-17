import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Шаг «Перевод», слева: через ChatGPT — 1) скопировать текст части с инструкцией, 2) вставить ответ.
// «Моделью» — погашено, пока перевод моделью не сделан.
Rectangle {
    id: root
    width: 330
    color: Theme.panel
    clip: true
    readonly property var res: Chapter.pasted
    readonly property bool warn: res.kind === "warn"
    property alias answer: answerEdit.text
    property bool table: false   // открыта таблица всех фраз главы

    // «№ 12» в итоге — жёлтым; остальное — как есть
    function styled(t) {
        return t.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                .replace(/&lt;w&gt;/g, "<font color='" + Theme.warn + "'>").replace(/&lt;\/w&gt;/g, "</font>")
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
                items: [{ text: "Через ChatGPT", value: "chatgpt" }, { text: "Моделью", value: "model", on: false }]
                value: "chatgpt"
            }
        }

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

        // Итог вставки: зелёный — всё хорошо; жёлтый — проверь; красный — не разобрался
        Rectangle {
            id: card
            visible: root.res.kind !== undefined
            width: parent.width
            height: cardCol.implicitHeight + (root.warn ? 24 : 20)
            radius: 8
            color: root.res.kind === "warn" ? "#1af0b429" : root.res.kind === "error" ? "#1af2555a" : "#1a3ecf8e"
            border.width: root.warn ? 1 : 0; border.color: "#59f0b429"
            Column {
                id: cardCol
                x: 12; y: root.warn ? 12 : 10; width: parent.width - 24
                spacing: 8
                Row {
                    visible: root.warn && root.res.title.length > 0
                    width: parent.width; spacing: 8
                    Icon { y: 1; path: Icons.warn; size: 15; stroke: 2; color: Theme.warn }
                    TText { width: parent.width - 23; text: root.res.title || ""; size: 12; w: 700; color: Theme.warn; wrapMode: Text.WordWrap
                        lineHeight: Math.round(1.45 * 12); lineHeightMode: Text.FixedHeight }
                }
                Repeater {
                    model: root.res.lines || []
                    Row {
                        id: ln
                        required property var modelData
                        required property int index
                        // у зелёного и красного итога значок слева от первой строки
                        readonly property bool mark: !root.warn && index === 0
                        width: cardCol.width; spacing: 10
                        Icon { visible: ln.mark; y: 1; path: root.res.kind === "error" ? Icons.warn : Icons.check; size: 15; stroke: 2.2
                            color: root.res.kind === "error" ? Theme.err : Theme.ok }
                        TText {
                            width: parent.width - (ln.mark ? 25 : 0)
                            text: root.styled(ln.modelData.text); textFormat: Text.StyledText
                            size: 12; color: ln.modelData.dim ? Theme.dim : Theme.text; wrapMode: Text.WordWrap
                            lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                        }
                    }
                }
            }
        }
    }

    function accept() {
        if (answerEdit.text.trim().length === 0 || Chapter.busy)
            return
        Chapter.pasteAnswer(answerEdit.text)
    }
}
