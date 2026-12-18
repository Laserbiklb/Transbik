import QtQuick
import QtQuick.Effects
import Transbik

// Перед «Старт», когда выбран Qwen, а ему нечем работать (макет NoComfy):
// comfy — «Для Qwen нужен ComfyUI»: что скачать (ComfyUI portable под драйвер, если его нет; советуемая модель Qwen,
//   если её нет), свободное место; «Взять LaMa вместо Qwen» / «Отмена» / «Скачать · ~N ГБ»;
// nvidia — «Qwen считается только на NVIDIA»: умная заливка LaMa уже включена — «Понятно».
// Enter — главная кнопка, Esc — отмена.
FocusScope {
    id: root
    property string kind: "comfy"          // comfy | nvidia
    signal download()                       // скачать ComfyUI и модель
    signal useLama()                        // взять LaMa вместо Qwen (и «Понятно» у nvidia)
    signal canceled()
    anchors.fill: parent
    visible: false
    z: 100
    readonly property var st: Models.comfy
    readonly property var tier: { const r = st.recommended; for (const t of (st.tiers || [])) if (t.key === r) return t; return {} }
    readonly property bool needComfy: !st.installed && !st.found
    readonly property bool needModel: !st.modelsReady
    readonly property int totalGb: Math.round((needComfy ? Number(String(st.archiveGb).replace(",", ".")) : 0) + (needModel ? (tier.left || 0) / 1e9 : 0))
    function open(k) { kind = k; visible = true; forceActiveFocus() }
    function close() { visible = false }
    function accept() { close(); if (kind === "nvidia") root.useLama(); else root.download() }
    function cancel() { close(); if (kind === "nvidia") root.useLama(); else root.canceled() }
    Keys.onReturnPressed: accept()
    Keys.onEnterPressed: accept()
    Keys.onEscapePressed: cancel()

    Rectangle { anchors.fill: parent; color: "#99000000"; MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (w) => w.accepted = true } }
    Rectangle {
        id: box
        anchors.centerIn: parent
        width: Math.min(root.kind === "nvidia" ? 520 : 600, root.width - 80)
        height: col.height
        radius: 14
        color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 30; blur: 80; radius: parent.radius; color: "#99000000" }
        Column {
            id: col
            width: parent.width
            // заголовок
            Item {
                width: parent.width; height: head.height + 18 + 4
                Row {
                    id: head
                    x: 20; y: 18
                    width: parent.width - 40
                    spacing: 12
                    Rectangle {
                        width: 36; height: 36; radius: 10
                        readonly property color c: root.kind === "nvidia" ? Theme.warn : Theme.acc
                        color: Qt.rgba(c.r, c.g, c.b, 0.13)
                        Icon { anchors.centerIn: parent; path: root.kind === "nvidia" ? Icons.warn : Icons.gpu; size: 18; stroke: 2; color: parent.c }
                    }
                    Column {
                        width: parent.width - 48 - 42
                        spacing: 4
                        TText { width: parent.width; size: 17; w: 800; wrapMode: Text.WordWrap
                            text: root.kind === "nvidia" ? "Qwen считается только на NVIDIA" : "Для Qwen нужен ComfyUI" }
                        TText { width: parent.width; color: Theme.dim; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
                            text: root.kind === "nvidia" ? "На этом компьютере нет видеокарты NVIDIA, а Qwen в ComfyUI работает только на ней."
                                : "Текст поверх рисунка стирает Qwen через ComfyUI. Скачаю и поставлю в папку программы, запускать его будет сам Transbik 2." }
                    }
                }
                IconButton { x: parent.width - 20 - 30; y: 18; icon: Icons.close; iconSize: 15; tip: "Закрыть"; onClicked: root.cancel() }
            }
            Column {
                x: 20; width: parent.width - 40
                topPadding: 12; bottomPadding: 16
                spacing: 12
                // ---- нет ComfyUI или модели: что скачать ----
                Repeater {
                    model: root.kind === "comfy" ? [
                        { on: root.needComfy, t: "ComfyUI portable", d: "сборка под твой драйвер · архив ~" + root.st.archiveGb + " ГБ, удалится после распаковки",
                          v: "~ " + Math.round(Number(String(root.st.diskGb).replace(",", "."))) + " ГБ на диске" },
                        { on: root.needModel, t: "Qwen-Image 2.1 «" + (root.tier.title || "") + "»", d: "советую для видеокарты " + (root.tier.vram || "") + " · " + (root.tier.note || ""),
                          v: "~ " + Math.round((root.tier.left || 0) / 1e9) + " ГБ" }] : []
                    Rectangle {
                        required property var modelData
                        visible: modelData.on
                        width: parent.width; height: visible ? rowCol.height + 20 : 0
                        radius: 8; color: Theme.raised
                        Column {
                            id: rowCol
                            x: 12; y: 10; width: parent.width - 24 - vt.width - 12
                            TText { text: modelData.t; w: 600 }
                            TText { width: parent.width; text: modelData.d; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight }
                        }
                        TText { id: vt; anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; text: modelData.v; w: 700 }
                    }
                }
                Item {
                    visible: root.kind === "comfy"
                    width: parent.width; height: 18
                    TText { text: "Свободно на диске " + root.st.drive; color: Theme.dim }
                    TText { anchors.right: parent.right; text: root.st.freeGb + " ГБ"; w: 700 }
                }
                TText {
                    visible: root.kind === "comfy"
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Уже стоит ComfyUI (Desktop или portable)? Укажи его в «ComfyUI и Qwen» — модели можно взять оттуда без загрузки. Выбрать другую модель Qwen — там же."
                }
                // ---- нет NVIDIA ----
                Rectangle {
                    visible: root.kind === "nvidia"
                    width: parent.width; height: visible ? lamaText.height + 24 : 0
                    radius: 8; color: Theme.raised
                    Icon { x: 12; y: 14; path: Icons.check; size: 14; stroke: 2; color: Theme.ok }
                    TText { id: lamaText; x: 12 + 14 + 10; y: 12; width: parent.width - 12 - 14 - 10 - 12; wrapMode: Text.WordWrap; lineHeight: 1.5 * 13; lineHeightMode: Text.FixedHeight
                        text: "Пользуйся умной заливкой LaMa: в разы быстрее, без ComfyUI, на сложном рисунке чуть хуже. Она уже включена в «Чистка: LaMa»." }
                }
                TText {
                    visible: root.kind === "nvidia"
                    width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap; lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
                    text: "Остальное работает как обычно: поиск, распознавание, LaMa и «По объекту» считаются на видеокарте (DirectML) или процессоре."
                }
            }
            Rectangle { width: parent.width; height: 1; color: Theme.line }
            Item {
                width: parent.width; height: 62
                Row {
                    anchors.right: parent.right; anchors.rightMargin: 20
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    TButton { visible: root.kind === "comfy"; text: "Взять LaMa вместо Qwen"; onClicked: { root.close(); root.useLama() } }
                    TButton { visible: root.kind === "comfy"; text: "Отмена"; onClicked: root.cancel() }
                    TButton { kind: "primary"; text: root.kind === "nvidia" ? "Понятно" : "Скачать · ~" + root.totalGb + " ГБ"; onClicked: root.accept() }
                }
            }
        }
    }
}
