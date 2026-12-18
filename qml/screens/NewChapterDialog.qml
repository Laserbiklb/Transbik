import QtQuick
import QtQuick.Effects
import Transbik

// «Новая глава» (макет NewChapter): в первый раз, когда открывается новая папка, — в каких форматах записывать готовые
// файлы (PNG, JPG, WebP, PSD со слоями; можно несколько), предел веса файла (сжатие подбирается само; под полем —
// сколько страниц от него станут хуже), «Оригинал» скрытым слоем в PSD. Отмечено как в прошлый раз (умолчания из
// настроек «Готовые файлы»); выбор запоминается для следующей новой главы. Потом всё меняется в настройках главы.
// «Отмена» и Esc — глава остаётся открытой с прошлым выбором. Enter — главная кнопка.
FocusScope {
    id: root
    signal done()
    anchors.fill: parent
    visible: false
    z: 100
    property var o: ({})                    // выбор в окне
    property var est: ({})                  // оценка предела веса
    function open() {
        o = Chapter.outputDefaultsMap()
        est = {}
        visible = true
        forceActiveFocus()
        estimate()
    }
    function set(k, v) { const c = Object.assign({}, o); c[k] = v; o = c; estimate() }
    function estimate() { if (o.limitOn) estTimer.restart(); else est = {} }
    Timer { id: estTimer; interval: 250; onTriggered: Chapter.estimateLimit(root.o) }
    Connections { target: Chapter; function onLimitEstimated(r) { if (root.visible) root.est = r } }
    function accept() { visible = false; Chapter.setOutput(o, true); root.done() }
    function cancel() { visible = false; Chapter.setOutput(Chapter.outputDefaultsMap(), false); root.done() }
    Keys.onReturnPressed: accept()
    Keys.onEnterPressed: accept()
    Keys.onEscapePressed: cancel()
    // хоть один формат: последнюю галочку не снять
    readonly property int count: (o.png ? 1 : 0) + (o.jpg ? 1 : 0) + (o.webp ? 1 : 0) + (o.psd ? 1 : 0)

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(620, root.width - 80)
        height: col.height
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
        Column {
            id: col
            width: parent.width
            Item {
                width: parent.width; height: 18 + head.height + 6
                Column {
                    id: head
                    x: 20; y: 18
                    width: parent.width - 40 - 40
                    spacing: 4
                    TText { text: "Новая глава"; size: 18; w: 800 }
                    TText { width: parent.width; elide: Text.ElideMiddle; color: Theme.dim
                        text: Chapter.folderPath + " · " + Chapter.pageCount + " стр." }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.cancel() }
            }
            Column {
                x: 20; width: parent.width - 40
                topPadding: 14; bottomPadding: 14
                spacing: 14
                TText { textFormat: Text.StyledText; w: 600
                    text: "В каких форматах записывать готовые файлы? <font color='" + Theme.faint + "'><span style='font-weight:400'>Можно несколько.</span></font>" }
                Grid {
                    columns: 2; columnSpacing: 10; rowSpacing: 10
                    Repeater {
                        model: [{ k: "png", t: "PNG", d: "Без потерь. Подходит для всего.", v: "" },
                                { k: "jpg", t: "JPG", d: "Меньше вес.", v: "качество " + (root.o.jpgQuality || 90) },
                                { k: "webp", t: "WebP", d: "Меньше вес, можно без потерь.", v: root.o.webpLossless ? "без потерь" : "качество " + (root.o.webpQuality || 90) },
                                { k: "psd", t: "PSD со слоями", d: "Для правки в Photoshop.", v: "" }]
                        Rectangle {
                            id: card
                            required property var modelData
                            readonly property bool on: root.o[modelData.k] === true
                            width: (col.width - 40 - 10) / 2
                            height: 90
                            radius: 10
                            color: ca.containsMouse ? Theme.hover : Theme.raised
                            border.width: on ? 1.5 : 0
                            border.color: Theme.acc
                            Column {
                                x: 14; y: 14
                                width: parent.width - 28
                                spacing: 6
                                Row {
                                    spacing: 10
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 18; height: 18; radius: 5
                                        color: card.on ? Theme.btn : "transparent"
                                        border.width: card.on ? 0 : 1.5
                                        border.color: Theme.faint
                                        Icon { anchors.centerIn: parent; visible: card.on; path: Icons.check; size: 12; stroke: 2.4; color: "white" }
                                    }
                                    TText { anchors.verticalCenter: parent.verticalCenter; text: card.modelData.t; size: 14; w: 700 }
                                }
                                TText { text: card.modelData.d; size: 12; color: Theme.faint }
                                TText { visible: card.modelData.v.length > 0; text: card.modelData.v; size: 12; color: Theme.dim }
                            }
                            MouseArea {
                                id: ca
                                anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                                onClicked: if (!card.on || root.count > 1) root.set(card.modelData.k, !card.on)
                            }
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: card.modelData.t
                            Accessible.checked: card.on
                        }
                    }
                }
                Row {
                    height: 32
                    spacing: 12
                    TText { width: 96; anchors.verticalCenter: parent.verticalCenter; text: "Предел веса"; color: Theme.dim }
                    TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: root.o.limitOn === true; onToggled: (on) => root.set("limitOn", on) }
                    TField {
                        id: mb
                        anchors.verticalCenter: parent.verticalCenter
                        width: 64
                        enabled: root.o.limitOn === true
                        text: String(root.o.limitMb || 5).replace(".", ",")
                        validator: RegularExpressionValidator { regularExpression: /^\d{0,3}([.,]\d{0,2})?$/ }
                        warnColor: root.est.strong > 0 ? Theme.err : root.est.slight > 0 ? Theme.warn : "transparent"
                        onTextEdited: { const v = Number(text.replace(",", ".")); if (v > 0) root.set("limitMb", v) }
                    }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "МБ — сжатие подберётся само"; color: Theme.faint }
                }
                LimitNote {
                    x: 108; width: parent.width - 108
                    visible: root.o.limitOn === true
                    est: root.est
                    prefix: ""
                }
                Row {
                    height: 32
                    spacing: 12
                    TText { width: 96; anchors.verticalCenter: parent.verticalCenter; text: "В PSD"; color: Theme.dim }
                    TSwitch { anchors.verticalCenter: parent.verticalCenter; checked: root.o.psdOriginal === true; onToggled: (on) => root.set("psdOriginal", on) }
                    TText { anchors.verticalCenter: parent.verticalCenter; text: "Оригинал скрытым слоем" }
                }
                TText { width: parent.width; wrapMode: Text.WordWrap; size: 12; color: Theme.faint; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Отмечено как в прошлый раз. Потом всё меняется в настройках главы." }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { text: "Отмена"; onClicked: root.cancel() }
                    TButton { kind: "primary"; text: "Дальше: улучшение картинок"; onClicked: root.accept() }
                }
            }
        }
    }
}
