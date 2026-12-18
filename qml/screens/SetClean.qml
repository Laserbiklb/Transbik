import QtQuick
import Transbik

// Настройки → Чистка и вставка (макет SetClean). Умолчания для всех глав.
// «Чем стирать»: Qwen (ComfyUI) или умная заливка LaMa. Qwen не готов (нет ComfyUI или модели), а LaMa есть — стирает LaMa.
Grid {
    id: page
    readonly property bool wide: width >= 1000   // узкое окно — карточки в одну колонку
    columns: wide ? 2 : 1
    readonly property string title: "Чистка и вставка"
    readonly property string sub: "Умолчания для всех глав."
    readonly property real colWidth: wide ? (width - 16) / 2 : width
    property bool fast: App.setting("clean/fast", true)
    property string sfx: App.setting("find/sfx", "translate")
    property string method: App.setting("clean/method", "qwen")
    Connections {
        target: App
        function onSettingChanged(key) {
            if (key === "clean/fast") page.fast = App.setting("clean/fast", true)
            if (key === "find/sfx") page.sfx = App.setting("find/sfx", "translate")
            if (key === "clean/method") page.method = App.setting("clean/method", "qwen")
        }
    }
    spacing: 16
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Простые пузыри"
            SettingsRow {
                label: "Чистить сразу"
                TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: page.fast; onToggled: (on) => App.setSetting("clean/fast", on) }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "без нейросети, если текст на ровном фоне" }
            }
            Note { text: "Буквы закрашиваются цветом фона вместе с размытым краем. Если после этого в рамке остались буквы — заливка отменяется и фразу стирает нейросеть. Общая для всех глав." }
        }
        SettingsCard {
            title: "Текст поверх рисунка"
            SettingsRow {
                label: "Чем стирать"
                Segmented {
                    items: [{ text: "Qwen (ComfyUI)", value: "qwen" }, { text: "Умная заливка LaMa", value: "lama" }]
                    value: page.method
                    onPicked: (v) => App.setSetting("clean/method", v)
                }
            }
            Note { text: "LaMa в разы быстрее и без ComfyUI, но на сложном рисунке хуже. Если ComfyUI не найден, а LaMa скачана — включается сама. Скорость и модель Qwen — в «ComfyUI и Qwen»." }
        }
    }
    Column {
        width: page.colWidth
        spacing: 16
        SettingsCard {
            title: "Звуки — для новых глав"
            SettingsRow {
                label: "Звуки"
                Segmented {
                    items: [{ text: "Переводить", value: "translate" }, { text: "Только стирать", value: "erase" }, { text: "Не трогать", value: "skip" }]
                    value: page.sfx
                    onPicked: (v) => App.setSetting("find/sfx", v)
                }
            }
            Note { text: "У открытой главы — в её настройках. Отдельный звук всегда можно добавить или убрать вручную." }
        }
        SettingsCard {
            title: "Вставка перевода"
            Note { text: "Перевод встаёт как оригинал: размер, регистр, выравнивание, поворот, цвет и обводка берутся с оригинальных букв. Ручное всегда главнее найденного. Числа подбора — в коде, здесь не настраиваются." }
        }
    }
}
