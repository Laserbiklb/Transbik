import QtQuick
import Transbik

// Настройки → Готовые файлы (макет SetOutput). Умолчания для новых глав (окно «Новая глава» предлагает их);
// у открытой главы — в её настройках. Под пределом веса — что он сделает с качеством на страницах открытой главы.
Grid {
    id: page
    readonly property bool wide: width >= 1000
    columns: wide ? 2 : 1
    readonly property real colWidth: wide ? (width - 16) / 2 : width
    readonly property string title: "Готовые файлы"
    readonly property string sub: "Умолчания для новых глав. У открытой главы — в её настройках."
    property var o: Chapter.outputDefaultsMap()
    property var est: ({})
    function set(k, v) {
        App.setSetting("output/" + k, v)
        o = Chapter.outputDefaultsMap()
        if (o.limitOn && Chapter.isOpen) estTimer.restart(); else est = {}
    }
    Timer { id: estTimer; interval: 250; onTriggered: Chapter.estimateLimit(page.o) }
    Connections { target: Chapter; function onLimitEstimated(r) { page.est = r } }
    Component.onCompleted: if (o.limitOn && Chapter.isOpen) Chapter.estimateLimit(o)
    spacing: 16

    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Форматы — для новых глав"
            FormatChips { o: page.o; onToggled: (k, on) => page.set(k, on) }
            SettingsRow {
                label: "Качество JPG"
                TSlider {
                    anchors.verticalCenter: parent.verticalCenter
                    width: page.colWidth - 40 - 108 - 48
                    position: ((page.o.jpgQuality || 90) - 1) / 99
                    onMoved: (p) => page.set("jpgQuality", Math.round(1 + p * 99))
                }
                TText { anchors.verticalCenter: parent.verticalCenter; width: 36; horizontalAlignment: Text.AlignRight; text: page.o.jpgQuality || 90; w: 600 }
            }
            SettingsRow {
                label: "WebP"
                Segmented {
                    items: [{ text: "Качество " + (page.o.webpQuality || 90), value: false }, { text: "Без потерь", value: true }]
                    value: page.o.webpLossless === true
                    onPicked: (v) => page.set("webpLossless", v)
                }
            }
            SettingsRow {
                label: "Предел веса"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: page.o.limitOn === true; onToggled: (on) => page.set("limitOn", on) }
                TField {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 72
                    enabled: page.o.limitOn === true
                    text: String(page.o.limitMb || 5).replace(".", ",") + " МБ"
                    warnColor: !page.o.limitOn ? "transparent" : page.est.strong > 0 ? Theme.err : page.est.slight > 0 ? Theme.warn : "transparent"
                    onEditingFinished: { const v = Number(text.replace(/[^\d.,]/g, "").replace(",", ".")); if (v > 0) page.set("limitMb", v); else text = String(page.o.limitMb || 5).replace(".", ",") + " МБ" }
                }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "на файл"; color: Theme.faint }
            }
            LimitNote {
                x: 108; width: parent.width - 108
                visible: page.o.limitOn === true && Chapter.isOpen && (page.est.total === undefined || page.est.strong > 0 || page.est.slight > 0)
                est: page.est
                prefix: "По открытой главе: "
            }
            Note { text: "Программа сжимает файл до предела и сравнивает с файлом без предела: жёлтым — станет немного хуже, красным — заметно хуже. Окно новой главы предлагает прошлый выбор. Предела ширины нет." }
        }
    }
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "PSD"
            SettingsRow {
                label: "Оригинал в PSD"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: page.o.psdOriginal === true; onToggled: (on) => page.set("psdOriginal", on) }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "скрытым слоем — PSD станет заметно больше" }
            }
            Note { text: "Слои снизу вверх: «Оригинал» (если включено), «Чистая страница», слои как в панели слоёв, сверху «Водяной знак». Режимы наложения, прозрачность и обтравка — как в PNG." }
        }
        SettingsCard {
            title: "Куда"
            Note { text: "В папке главы — Transbik › «Готово» и «С номерами». Имена — номер страницы по порядку: 1, 2, 3… Страницы без текста тоже копируются в «Готово», чтобы там была вся глава." }
            TButton { icon: Icons.folder; text: "Папка с готовыми открытой главы"; on: Chapter.isOpen; onClicked: Chapter.openReadyDir() }
        }
    }
}
