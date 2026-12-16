import QtQuick
import Transbik

// Настройки → Сохранение
Grid {
    id: page
    readonly property bool wide: width >= 1000   // узкое окно — карточки в одну колонку
    columns: wide ? 2 : 1
    readonly property string title: "Сохранение"
    readonly property string sub: "Всё сохраняется сразу, кнопки «Сохранить» здесь нет."
    property int every: App.setting("save/every", 2)
    property int steps: App.setting("undo/steps", 60)
    Connections {
        target: App
        function onSettingChanged(key) {
            if (key === "save/every") page.every = App.setting("save/every", 2)
            if (key === "undo/steps") page.steps = App.setting("undo/steps", 60)
        }
    }
    spacing: 16
    Column {
        width: page.wide ? (page.width - 16) / 2 : page.width
        spacing: 16
        SettingsCard {
            title: "Автосохранение"
            SettingsRow {
                label: "Сохранять"
                Segmented {
                    items: [{ text: "1 мин", value: 1 }, { text: "2 мин", value: 2 }, { text: "5 мин", value: 5 }, { text: "После каждого действия", value: 0 }]
                    value: page.every
                    onPicked: (v) => App.setSetting("save/every", v)
                }
            }
            SettingsRow {
                label: "Сейчас"
                TButton { text: "Сохранить · Ctrl+S"; on: Chapter.isOpen; onClicked: Chapter.save() }
            }
            Note { text: "Сохраняется только изменившееся, в фоне — окно не замирает. Запись не может испортить файл: сначала пишется копия, потом подменяет старый. Результаты тяжёлой работы (найденный текст, чистка, сделанные страницы) пишутся в проект сразу." }
        }
        SettingsCard {
            title: "Закрытие и вылет"
            Note { text: "При обычном закрытии несохранённое сохраняется само, без вопроса. После вылета программа открывает главу на той же странице и шаге и говорит, с какого времени сохранение." }
        }
    }
    Column {
        width: page.wide ? (page.width - 16) / 2 : page.width
        spacing: 16
        SettingsCard {
            title: "Отмена и история"
            SettingsRow {
                label: "Шагов отмены"
                TField {
                    id: stepsField
                    width: 70
                    text: page.steps
                    validator: IntValidator { bottom: 10; top: 500 }
                    bad: !acceptableInput
                    onEditingFinished: if (acceptableInput) App.setSetting("undo/steps", Number(text)); else text = page.steps
                }
                TText { anchors.verticalCenter: parent.verticalCenter; text: "больше — больше места на диске"; size: 12; color: Theme.faint }
            }
            Note { text: "История и снимки сохраняются вместе с проектом: закрыл главу или программа вылетела — после открытия Ctrl+Z работает дальше." }
        }
        SettingsCard {
            title: "Готовые файлы"
            Note { text: "Ctrl+S и автосохранение пишут только проект. Готовые файлы — по кнопке «Релиз» или в конце «Старт»." }
        }
    }
}
