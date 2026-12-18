import QtQuick
import Transbik

// Настройки → ComfyUI и Qwen (макет SetComfy). Только для видеокарт NVIDIA.
// ComfyUI: состояние (свой — запущен, порт), адрес чужого ComfyUI (пусто — программа запускает свой), «Скачать», если
// своего нет. Модель Qwen-Image 2.1 на выбор — «Лёгкий», «Стандарт», «Максимум»: вес, «Скачать», «Выбрать», «Удалить»,
// «выбрана», «советую». Скорость: «Быстро», «Обычно», «Качество» (пока не выбрано вручную — по модели).
// «Взять модели у другого ComfyUI…» — папка ComfyUI, чьи модели взять; «Свой workflow (Export API)…» — свой граф
// вместо встроенного; «Указать свою модель…» — свой главный файл модели («Своя» в списке).
// «Загружать Qwen заранее» — прогрев: когда перевод вставлен, ComfyUI запускается и Qwen загружается до «Старт».
Grid {
    id: page
    readonly property bool wide: width >= 1000
    columns: wide ? 2 : 1
    readonly property real colWidth: wide ? (width - 16) / 2 : width
    readonly property var st: Models.comfy
    readonly property var rec: { for (const t of (st.tiers || [])) if (t.key === st.recommended) return t; return {} }
    readonly property string title: "ComfyUI и Qwen"
    readonly property string sub: !st.nvidia ? "Только для видеокарт NVIDIA. На этом компьютере её нет — текст поверх рисунка стирает умная заливка LaMa."
        : "Только для видеокарт NVIDIA. " + (st.vramGb > 0 ? "Видеокарта " + st.vramGb + " ГБ — советую «" + (rec.title || "") + "»." : "Советую «" + (rec.title || "") + "».")
    property string url: App.setting("comfy/url", "")
    property string speed: App.setting("comfy/speed", "")
    property bool prewarm: App.setting("comfy/prewarm", true)
    Connections {
        target: App
        function onSettingChanged(key) {
            if (key === "comfy/url") page.url = App.setting("comfy/url", "")
            if (key === "comfy/speed") page.speed = App.setting("comfy/speed", "")
            if (key === "comfy/prewarm") page.prewarm = App.setting("comfy/prewarm", true)
            if (key.startsWith("comfy/")) Models.refreshComfy()
        }
    }
    // состояние обновляется, пока страница открыта (ComfyUI запустился, скачалось)
    Timer { interval: 2000; repeat: true; running: page.visible; onTriggered: Models.refreshComfy() }
    // пока не выбрано вручную: «Лёгкая» — Быстро, остальные — Обычно
    readonly property string speedNow: speed !== "" ? speed : st.gguf ? "fast" : "normal"
    property var picker: null        // своё окно выбора (из окна настроек)
    spacing: 16

    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "ComfyUI"
            SettingsRow {
                label: "Состояние"
                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6
                    readonly property bool good: page.st.running || page.url.length > 0
                    readonly property color c: good ? Theme.ok : page.st.found ? Theme.dim : Theme.faint
                    Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; radius: 3; color: parent.c }
                    TText {
                        anchors.verticalCenter: parent.verticalCenter; size: 12; color: parent.c
                        text: page.url.length > 0 ? "по адресу из настроек"
                            : page.st.running ? (page.st.installed ? "свой" : "другой") + " · запущен · порт " + page.st.port
                            : page.st.installed ? "свой · " + (page.st.version ? "версия " + page.st.version + " · " : "") + "запустится сам, когда нужен Qwen"
                            : page.st.found ? "другой · запустится сам, когда нужен Qwen"
                            : Models.qwenDownloading ? "ставится…" : "не установлен"
                    }
                }
                TButton {
                    visible: !page.st.installed && !page.st.found && page.url.length === 0 && !Models.qwenDownloading
                    text: "Скачать · ~" + page.st.archiveGb + " ГБ"
                    on: page.st.nvidia
                    onClicked: Models.installQwen(page.st.current !== "" ? page.st.current : page.st.recommended)
                }
            }
            SettingsRow {
                label: "Адрес"
                TField {
                    width: page.colWidth - 40 - 108
                    text: page.url
                    placeholderText: "пусто — программа запускает свой"
                    onEditingFinished: App.setSetting("comfy/url", text.trim())
                }
            }
            SettingsRow {
                label: "Загружать Qwen заранее"
                TSwitch {
                    anchors.verticalCenter: parent.verticalCenter
                    checked: page.prewarm
                    onToggled: (on) => App.setSetting("comfy/prewarm", on)
                }
            }
            Note { text: "Пока Qwen загружен заранее, занято много памяти видеокарты. Первый запуск ComfyUI — минута-две." }
            Row {
                spacing: 8
                TButton {
                    text: "Взять модели у другого ComfyUI…"
                    on: !Models.qwenDownloading
                    onClicked: page.picker.ask("Папка другого ComfyUI", "folder", [], "Взять модели", "picker/comfy",
                                               (f) => page.comfyNote = Models.addOtherComfy(f))
                }
                TButton {
                    text: "Свой workflow (Export API)…"
                    onClicked: page.picker.ask("Свой workflow (Export API)", "file", ["json"], "Взять workflow", "picker/comfy", (f) => {
                        const e = Models.setWorkflow(f)
                        page.comfyNote = e.length > 0 ? e : "Свой workflow взят: Qwen стирает по нему."
                    })
                }
            }
            // свой workflow: какой и «Убрать» (снова встроенный)
            Row {
                visible: (page.st.workflow || "").length > 0
                spacing: 6
                TText { text: "Свой workflow:"; size: 12; color: Theme.dim }
                TText { text: page.st.workflow || ""; size: 12; w: 600 }
                TText { text: "·"; size: 12; color: Theme.faint }
                TText {
                    text: "Убрать"; size: 12; w: 600; color: Theme.acc
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { Models.removeWorkflow(); page.comfyNote = "" } }
                }
            }
            Note { visible: page.comfyNote.length > 0; text: page.comfyNote }
        }
    }
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Модель Qwen-Image 2.1"
            Repeater {
                model: page.st.tiers || []
                Rectangle {
                    id: tr
                    required property var modelData
                    width: page.colWidth - 40
                    height: Math.max(48, tcol.height + 20)
                    radius: 8
                    color: modelData.current ? Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.10) : Theme.raised
                    border.width: modelData.current ? 1 : 0
                    border.color: Qt.rgba(Theme.acc.r, Theme.acc.g, Theme.acc.b, 0.4)
                    Column {
                        id: tcol
                        x: 12; anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 24 - tact.width - 10
                        TText { textFormat: Text.StyledText; w: 700
                            text: tr.modelData.title + " <font color='" + Theme.faint + "'><span style='font-weight:500;font-size:12px'>~ " + tr.modelData.gb + " ГБ</span></font>" }
                        TText { width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; elide: Text.ElideMiddle; maximumLineCount: tr.modelData.custom ? 2 : 0
                            text: tr.modelData["for"] + " · " + tr.modelData.note
                                  + (tr.modelData.downloading ? " · качается" : !tr.modelData.ready && tr.modelData.leftGb > 0 && tr.modelData.leftGb < tr.modelData.gb ? " · осталось " + tr.modelData.leftGb + " ГБ" : "") }
                    }
                    Row {
                        id: tact
                        anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                        spacing: 6
                        Rectangle { visible: tr.modelData.current; anchors.verticalCenter: parent.verticalCenter; width: c1.implicitWidth + 16; height: 20; radius: 6; color: Theme.raised
                            TText { id: c1; anchors.centerIn: parent; text: "выбрана"; size: 11; w: 600; color: Theme.ok } }
                        Rectangle { visible: tr.modelData.recommended; anchors.verticalCenter: parent.verticalCenter; width: c2.implicitWidth + 16; height: 20; radius: 6; color: Theme.raised
                            TText { id: c2; anchors.centerIn: parent; text: "советую"; size: 11; w: 600; color: Theme.acc } }
                        TButton { visible: !tr.modelData.ready && !tr.modelData.downloading && tr.modelData.custom !== true; text: tr.modelData.legacy ? "Взять" : "Скачать"; on: page.st.nvidia && !Models.qwenDownloading
                            onClicked: Models.downloadTier(tr.modelData.key, false) }
                        TButton { visible: !tr.modelData.current; text: "Выбрать"; on: !Models.qwenDownloading || !tr.modelData.downloading
                            onClicked: { if (tr.modelData.ready) Models.selectTier(tr.modelData.key); else Models.downloadTier(tr.modelData.key, true) } }
                        // файлы выбранной модели не удаляются — сначала выбрать другую. «Своя» — «Убрать» из списка (свой файл не трогается)
                        TButton { visible: (tr.modelData.current || tr.modelData.removable > 0 || tr.modelData.custom === true) && !tr.modelData.downloading
                            text: tr.modelData.custom === true ? "Убрать" : "Удалить"; textColor: Theme.err
                            onClicked: page.note = tr.modelData.current ? "Это выбранная модель: сначала выбери другую — файлы выбранной не удаляются."
                                                                         : Models.removeTier(tr.modelData.key) }
                    }
                }
            }
            Note { visible: page.note.length > 0; text: page.note }
            TText {
                text: "Указать свою модель…"; size: 12; w: 600; color: Theme.acc
                opacity: Models.qwenDownloading ? 0.45 : 1
                MouseArea {
                    anchors.fill: parent; cursorShape: Qt.PointingHandCursor; enabled: !Models.qwenDownloading
                    onClicked: page.picker.ask("Своя модель Qwen", "file", ["safetensors", "gguf"], "Взять модель", "picker/comfy", (f) => {
                        page.note = ""
                        Models.useOwnModel(f)
                    })
                }
            }
        }
        SettingsCard {
            title: "Скорость и качество"
            SettingsRow {
                label: "Режим"
                Segmented {
                    items: [{ text: "Быстро", value: "fast" }, { text: "Обычно", value: "normal" }, { text: "Качество", value: "quality" }]
                    value: page.speedNow
                    onPicked: (v) => App.setSetting("comfy/speed", v)
                }
            }
            Note { text: "Быстро — 14 шагов, 1280; Обычно — 25 шагов, 1536; Качество — 40 шагов, 1536. Пока не выбрано вручную: «Лёгкая» — Быстро, остальные — Обычно." }
            TText {
                visible: page.speed !== ""
                text: "Снова выбирать самой программе"; size: 12; w: 600; color: Theme.acc
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: App.setSetting("comfy/speed", "") }
            }
        }
    }
    property string note: ""       // итог «Удалить»
    property string comfyNote: ""  // итог «Взять модели у другого ComfyUI…» и «Свой workflow…»
}
