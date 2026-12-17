import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Настройки → Перевод. «Язык оригинала» и «Перед Qwen» погашены, пока этих функций нет.
Grid {
    id: page
    readonly property bool wide: width >= 1000   // узкое окно — карточки в одну колонку
    columns: wide ? 2 : 1
    readonly property string title: "Перевод"
    readonly property string sub: "Всё сохраняется сразу, кнопки «Сохранить» нет."
    property int perPart: App.setting("translate/perPart", 10)
    property string prompt: App.setting("translate/prompt", "")
    property bool spellOn: App.setting("spell/on", true)
    property var words: App.setting("spell/words", [])
    property string method: App.setting("translate/method", "chatgpt")
    property string url: App.setting("model/url", "")
    property string modelName: App.setting("model/name", "")
    Connections {
        target: App
        function onSettingChanged(key) {
            if (key === "translate/perPart") page.perPart = App.setting(key, 10)
            if (key === "translate/prompt") page.prompt = App.setting(key, "")
            if (key === "spell/on") page.spellOn = App.setting(key, true)
            if (key === "spell/words") page.words = App.setting(key, [])
            if (key === "translate/method") page.method = App.setting(key, "chatgpt")
            if (key === "model/url") page.url = App.setting(key, "")
            if (key === "model/name") page.modelName = App.setting(key, "")
        }
    }
    spacing: 16
    readonly property real colWidth: wide ? (width - 16) / 2 : width

    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Способ перевода"
            SettingsRow {
                label: "Способ"
                Segmented {
                    itemHeight: 28
                    items: [{ text: "Через ChatGPT", value: "chatgpt" }, { text: "Моделью", value: "model" }]
                    value: page.method === "model" ? "model" : "chatgpt"
                    onPicked: (v) => { if (!Chapter.busy) App.setSetting("translate/method", v) }
                }
            }
            SettingsRow {
                label: "Часть для ChatGPT"
                TField {
                    width: 64
                    text: page.perPart
                    validator: IntValidator { bottom: 1; top: 50 }
                    bad: !acceptableInput
                    onEditingFinished: if (acceptableInput) App.setSetting("translate/perPart", Number(text)); else text = page.perPart
                }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "страниц в части (1–50)"; color: Theme.faint }
            }
        }
        SettingsCard {
            title: "Язык оригинала"
            opacity: 0.45; enabled: false
            SettingsRow {
                label: "Определять сам"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: true }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "по тексту первых страниц главы" }
            }
            SettingsRow {
                label: "Для новых глав"
                TSelect { width: 150; model: ["Английский"] }
                TSelect { width: 170; model: ["Слева направо"] }
            }
            Note { text: "Язык и порядок для новых глав выбираются, когда «Определять сам» выключено. У открытой главы — только в её настройках." }
        }
        SettingsCard {
            title: "Модель"
            // адрес любого сервиса с OpenAI-совместимым доступом; пусто — LM Studio на этом компьютере
            SettingsRow { label: "Адрес"; TField { width: page.colWidth - 40 - 108; text: page.url.length > 0 ? page.url : "http://127.0.0.1:1234/v1"
                onEditingFinished: App.setSetting("model/url", text.trim() === "http://127.0.0.1:1234/v1" ? "" : text.trim()) } }
            SettingsRow { label: "Модель"; TField { width: page.colWidth - 40 - 108; text: page.modelName; placeholderText: "пусто — загруженная"
                onEditingFinished: App.setSetting("model/name", text.trim()) } }
            SettingsRow {
                label: "Ключ"
                TField { width: 220; echoMode: TextInput.Password; placeholderText: "не нужен"; text: App.secret("model/key")
                    onEditingFinished: App.setSecret("model/key", text) }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "только для платных сервисов"; size: 12; color: Theme.faint }
            }
            SettingsRow {
                label: ""
                readonly property var st: Chapter.modelState
                TButton { text: "Проверить"; icon: Icons.check; on: parent.parent.st.status !== "checking"; onClicked: Chapter.checkModel() }
                Row {
                    visible: parent.parent.st.status !== undefined && parent.parent.st.status !== "unknown"
                    anchors.verticalCenter: parent.verticalCenter; spacing: 6
                    readonly property var st: parent.parent.st
                    Spinner { visible: parent.st.status === "checking"; anchors.verticalCenter: parent.verticalCenter; size: 10 }
                    Rectangle { visible: parent.st.status !== "checking"; anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3
                        color: parent.st.status === "ok" ? Theme.ok : Theme.err }
                    TText {
                        anchors.verticalCenter: parent.verticalCenter; size: 12
                        width: Math.min(implicitWidth, page.colWidth - 40 - 108 - 120); elide: Text.ElideRight
                        color: parent.st.status === "ok" ? Theme.ok : parent.st.status === "error" ? Theme.err : Theme.faint
                        text: parent.st.status === "checking" ? "проверяю…"
                            : parent.st.status === "ok" ? parent.st.name + " отвечает" + (parent.st.model ? (parent.st.loaded ? " · загружена " : " · модель ") + parent.st.model : "")
                            : (parent.st.line || "")
                    }
                }
            }
            SettingsRow {
                label: "Перед Qwen"
                opacity: 0.45; enabled: false
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: true }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "Выгружать модель из LM Studio, чтобы хватило памяти" }
            }
        }
    }
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Текст задания для ChatGPT и модели"
            // своё задание; пусто — задание по умолчанию (оно и показано)
            Rectangle {
                width: parent.width; height: 150; radius: 8; color: Theme.raised
                border.width: promptEdit.activeFocus ? 1.5 : 0; border.color: Theme.acc
                ScrollView {
                    anchors.fill: parent; anchors.topMargin: 2; anchors.bottomMargin: 2
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    TextArea {
                        id: promptEdit
                        leftPadding: 12; rightPadding: 12; topPadding: 8; bottomPadding: 8
                        wrapMode: TextEdit.Wrap
                        font.family: Theme.font; font.pixelSize: 13
                        color: Theme.text; selectionColor: "#734d94ff"; selectedTextColor: Theme.text
                        background: null
                        selectByMouse: true
                        text: page.prompt.length > 0 ? page.prompt : App.defaultPrompt()
                        onTextChanged: App.setLineHeight(textDocument, 19.5)
                        Component.onCompleted: App.setLineHeight(textDocument, 19.5)
                        onActiveFocusChanged: if (!activeFocus) {
                            const t = text.trim()
                            App.setSetting("translate/prompt", t === App.defaultPrompt().trim() || t.length === 0 ? "" : text)
                            text = Qt.binding(() => page.prompt.length > 0 ? page.prompt : App.defaultPrompt())
                        }
                    }
                }
            }
            Row {
                spacing: 8
                TButton { text: "Вернуть по умолчанию"; icon: Icons.undo; on: page.prompt.length > 0; onClicked: App.setSetting("translate/prompt", "") }
                // язык оригинала пока всегда английский — подпись погашена, пока программа не определяет язык
                TText { anchors.verticalCenter: parent.verticalCenter; text: "Язык оригинала подставляется сам."; size: 12; color: Theme.faint; opacity: 0.45 }
            }
        }
        SettingsCard {
            title: "Проверка ошибок"
            SettingsRow {
                label: "Проверять"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: page.spellOn; onToggled: (on) => App.setSetting("spell/on", on) }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "LanguageTool, без интернета — словарь на компьютере" }
            }
            Item {
                width: parent.width; height: Math.max(32, words.height)
                TText { width: 96; height: 32; verticalAlignment: Text.AlignVCenter; text: "Свой словарь"; color: Theme.dim
                    y: (parent.height - height) / 2 }
                Flow {
                    id: words
                    x: 108; width: parent.width - 108
                    y: Math.max(0, (32 - height) / 2)
                    spacing: 6
                    Repeater {
                        model: page.words
                        Rectangle {
                            id: chip
                            required property string modelData
                            height: 26; radius: 13; color: Theme.raised
                            width: chipText.implicitWidth + 10 + 6 + 6 + 12
                            TText { id: chipText; x: 10; height: 26; verticalAlignment: Text.AlignVCenter; text: chip.modelData; size: 12; w: 500 }
                            Icon { x: chipText.x + chipText.implicitWidth + 6; anchors.verticalCenter: parent.verticalCenter; path: Icons.close; size: 12; color: xArea.containsMouse ? Theme.text : Theme.faint }
                            MouseArea { id: xArea; x: chipText.x + chipText.implicitWidth; width: parent.width - x; height: parent.height; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                onClicked: App.setSetting("spell/words", page.words.filter(w => w !== chip.modelData)) }
                        }
                    }
                    // «+ слово»: щелчок — поле для нового слова, Enter — добавить, Esc — передумать
                    Rectangle {
                        id: add
                        property bool typing: false
                        height: 26; radius: 13; color: "transparent"
                        border.width: 1; border.color: Theme.line
                        width: typing ? 140 : addText.implicitWidth + 20
                        TText { id: addText; visible: !add.typing; anchors.centerIn: parent; text: "+ слово"; size: 12; w: 600; color: Theme.acc }
                        TextInput {
                            id: addInput
                            visible: add.typing
                            x: 10; width: parent.width - 20; anchors.verticalCenter: parent.verticalCenter
                            font.family: Theme.font; font.pixelSize: 12; color: Theme.text
                            selectionColor: "#734d94ff"; clip: true
                            function done(keep) {
                                const w = text.trim()
                                if (keep && w.length > 0 && !page.words.some(x => x.toLowerCase() === w.toLowerCase()))
                                    App.setSetting("spell/words", page.words.concat([w]).sort((a, b) => a.localeCompare(b)))
                                text = ""; add.typing = false
                            }
                            Keys.onReturnPressed: done(true)
                            Keys.onEnterPressed: done(true)
                            Keys.onEscapePressed: done(false)
                            onActiveFocusChanged: if (!activeFocus && add.typing) done(true)
                        }
                        MouseArea { anchors.fill: parent; visible: !add.typing; cursorShape: Qt.PointingHandCursor
                            onClicked: { add.typing = true; addInput.forceActiveFocus() } }
                    }
                }
            }
        }
    }
}
