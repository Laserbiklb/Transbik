import QtQuick
import Transbik

// Настройки → открытая глава (макет ChapterLang): только для этой главы. Звуки, готовые файлы (форматы, предел
// веса — под полем, сколько страниц станут хуже), «Переделать все страницы заново». Язык и порядок чтения, шрифты
// главы, улучшение картинок — погашены, пока их нет в программе.
Grid {
    id: page
    readonly property bool wide: width >= 1000
    columns: wide ? 2 : 1
    readonly property real colWidth: wide ? (width - 16) / 2 : width
    readonly property string title: "Открытая глава · " + Chapter.name
    readonly property string sub: "Только для этой главы. Умолчания для новых глав — в разделах слева."
    readonly property var o: Chapter.output
    property var est: ({})
    function set(k, v) { const c = Object.assign({}, o); c[k] = v; Chapter.setOutput(c, false) }
    Timer { id: estTimer; interval: 250; onTriggered: Chapter.estimateLimit(page.o) }
    onOChanged: if (o.limitOn) estTimer.restart(); else est = {}
    Connections { target: Chapter; function onLimitEstimated(r) { page.est = r } }
    Component.onCompleted: if (o.limitOn) Chapter.estimateLimit(o)
    spacing: 16

    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Язык и порядок чтения"
            opacity: 0.45; enabled: false
            SettingsRow { label: "Язык оригинала"; TSelect { width: page.colWidth - 40 - 108; model: ["Само"] } }
            SettingsRow { label: "Порядок чтения"; TSelect { width: page.colWidth - 40 - 108; model: ["Само · слева направо"] } }
            Note { text: "Поменял — текст распознаётся заново и фразы перенумеровываются (сначала предупреждение, как у «Искать заново»). Автоопределение языка для новых глав выключается в настройках «Перевод»." }
        }
        SettingsCard {
            title: "Звуки"
            SettingsRow {
                label: "Звуки"
                Segmented {
                    items: [{ text: "Переводить", value: "translate" }, { text: "Только стирать", value: "erase" }, { text: "Не трогать", value: "skip" }]
                    value: Chapter.sfx
                    onPicked: (v) => Chapter.sfx = v
                }
            }
            Note { text: "«Только стирать» — найти и стереть, ничего не ставить. «Не трогать» — звуки не ищутся и остаются как в оригинале. Уже найденные звуки остаются до «Искать заново». Отдельный звук всегда можно добавить или убрать вручную." }
        }
        SettingsCard {
            title: "Шрифты главы"
            opacity: 0.45; enabled: false
            SettingsRow { label: "Реплики"; TSelect { width: page.colWidth - 40 - 108; model: [Chapter.fontName("dialog")] } }
            SettingsRow { label: "Звуки"; TSelect { width: page.colWidth - 40 - 108; model: [Chapter.fontName("sfx")] } }
            Note { text: "Общие для всей главы. Свой шрифт у отдельной фразы — в её панели." }
        }
    }
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Готовые файлы"
            FormatChips { o: page.o; onToggled: (k, on) => page.set(k, on) }
            SettingsRow {
                label: "Предел веса файла"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: page.o.limitOn === true; onToggled: (on) => page.set("limitOn", on) }
                TField {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 72
                    enabled: page.o.limitOn === true
                    text: String(page.o.limitMb || 5).replace(".", ",") + " МБ"
                    warnColor: !page.o.limitOn ? "transparent" : page.est.strong > 0 ? Theme.err : page.est.slight > 0 ? Theme.warn : "transparent"
                    onEditingFinished: { const v = Number(text.replace(/[^\d.,]/g, "").replace(",", ".")); if (v > 0) page.set("limitMb", v); else text = String(page.o.limitMb || 5).replace(".", ",") + " МБ" }
                }
            }
            LimitNote {
                x: 108; width: parent.width - 108
                visible: page.o.limitOn === true && (page.est.total === undefined || page.est.strong > 0 || page.est.slight > 0)
                est: page.est
            }
            Note { text: "Новые форматы появятся в «Готово» по кнопке «Релиз» или в конце «Старт», чистка не повторяется. Файлы выключенного формата убираются тогда же." }
            TButton { icon: Icons.folder; text: "Папка с готовыми"; onClicked: Chapter.openReadyDir() }
        }
        SettingsCard {
            title: "Улучшение картинок"
            opacity: 0.45; enabled: false
            SettingsRow { label: "Сейчас"; TText { anchors.verticalCenter: parent.verticalCenter; text: "не улучшалась" } }
            TButton { text: "Открыть окно улучшения…" }
        }
        SettingsCard {
            title: "Переделать главу"
            Note { text: "Стереть и вставить перевод на всех страницах заново, даже на готовых. Один шаг истории — Ctrl+Z вернёт." }
            TButton {
                kind: "danger"; text: "Переделать все страницы заново"
                on: !Chapter.busy
                onClicked: { const err = Chapter.redoAll(); if (err.length > 0) Chapter.showMessage(err) }
            }
        }
    }
}
