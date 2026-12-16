import QtQuick
import Transbik

// Настройки → Вид и окно
Grid {
    id: page
    readonly property bool wide: width >= 1000   // узкое окно — карточки в одну колонку
    columns: wide ? 2 : 1
    readonly property string title: "Вид и окно"
    readonly property string sub: "Внешний вид программы. Светлой темы нет."
    property string frame: App.setting("window/frame", "own")
    Connections {
        target: App
        function onSettingChanged(key) { if (key === "window/frame") page.frame = App.setting("window/frame", "own") }
    }
    spacing: 16
    Column {
        width: page.wide ? (page.width - 16) / 2 : page.width
        spacing: 16
        SettingsCard {
            title: "Окно"
            SettingsRow {
                label: "Рамка"
                Segmented {
                    items: [{ text: "Своя, в цветах программы", value: "own" }, { text: "Обычная Windows", value: "system" }]
                    value: page.frame
                    onPicked: (v) => App.setSetting("window/frame", v)
                }
            }
            Note { text: "Своя полоса заголовка ведёт себя как обычное окно: прилипание к краям, разворот, тень. Размер, место и развёрнутость запоминаются." }
            Note {
                visible: (page.frame === "own") !== App.ownFrame
                color: Theme.warn
                text: "Рамка поменяется после перезапуска программы."
            }
        }
    }
    Column {
        width: page.wide ? (page.width - 16) / 2 : page.width
        spacing: 16
        SettingsCard {
            title: "Масштаб страницы"
            Note { text: "100% — настоящий размер, точка в точку; приблизить можно до 3200%. «Целиком» — вся страница в окне. Колесо — шаг ×1,2 к месту под мышью, Shift+колесо — прокрутка. Средняя кнопка — тянуть страницу." }
        }
        SettingsCard {
            title: "Язык"
            Note { text: "Только русский." }
        }
    }
}
