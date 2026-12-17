import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import Transbik

// «Ошибки в главе · N»: все ошибки в переводе главы по номерам фраз. Щелчок — открыть страницу фразы и выбрать её.
// Ширина 330 + отступы 12, скругление 12 — как в макете SpellMenu.
Popup {
    id: root
    width: 354
    padding: 12
    background: Rectangle {
        radius: 12; color: Theme.panel
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" }
    }
    property real maxHeight: 600
    // ничего не осталось — окно закрывается само
    Connections { target: Chapter; function onSpellChanged() { if (Chapter.spellCount === 0) root.close() } }

    component WavyWord: Item {
        id: ww
        property string text
        property color color
        property int size: 13
        implicitWidth: t.implicitWidth; implicitHeight: t.implicitHeight
        TText { id: t; text: ww.text; size: ww.size; color: Theme.dim }
        Wave { x: 0; y: fmw.ascent + (t.height - fmw.height) / 2 + 2.5; width: t.implicitWidth; color: ww.color }
        FontMetrics { id: fmw; font: t.font }
    }

    contentItem: Column {
        spacing: 6
        Item {
            width: parent.width; height: 34
            TText { x: 2; anchors.verticalCenter: parent.verticalCenter; anchors.verticalCenterOffset: -2; text: "Ошибки в главе · " + Chapter.spellCount; size: 14; w: 700 }
            IconButton { anchors.right: parent.right; anchors.top: parent.top; icon: "M6 6 L18 18 M18 6 L6 18"; onClicked: root.close() }
        }
        ListView {
            id: errList
            width: parent.width
            height: Math.min(contentHeight, Math.max(120, root.maxHeight - 200))
            clip: true
            spacing: 6
            boundsBehavior: Flickable.StopAtBounds
            model: Chapter.spellList
            delegate: Rectangle {
                id: it
                required property var modelData
                readonly property bool sel: Chapter.selected === modelData.n
                width: errList.width; height: col.implicitHeight + 20; radius: 8
                color: sel ? "#1a4d94ff" : itArea.containsMouse ? "#0d4d94ff" : "transparent"
                Rectangle { x: 12; y: 15; width: 8; height: 8; radius: 4; color: it.modelData.kind === "spell" ? Theme.err : Theme.warn }
                Column {
                    id: col
                    x: 30; y: 10; width: parent.width - 42
                    TText { text: "№ " + it.modelData.n + " · стр. " + it.modelData.page; w: 600; lineHeight: 16; lineHeightMode: Text.FixedHeight }
                    Row {
                        height: 19.5
                        spacing: 4
                        WavyWord { anchors.verticalCenter: parent.verticalCenter; text: it.modelData.word; color: it.modelData.kind === "spell" ? Theme.err : Theme.warn }
                        TText { visible: it.modelData.fix.length > 0; anchors.verticalCenter: parent.verticalCenter; text: "→"; color: Theme.dim }
                        TText { visible: it.modelData.fix.length > 0; anchors.verticalCenter: parent.verticalCenter; text: it.modelData.fix.length > 0 ? it.modelData.fix[0] : ""; w: 700 }
                    }
                    TText { text: it.modelData.what; size: 12; color: Theme.faint }
                }
                MouseArea { id: itArea; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                    onClicked: Chapter.showSpellError(it.modelData.n, it.modelData.word) }
            }
        }
        Item { width: parent.width; height: 9; Rectangle { y: 4; width: parent.width; height: 1; color: Theme.line } }
        Row {
            spacing: 16
            WavyWord { text: "орфография"; size: 12; color: Theme.err }
            WavyWord { text: "грамматика и запятые"; size: 12; color: Theme.warn }
        }
        TText {
            width: parent.width; size: 12; color: Theme.faint; wrapMode: Text.WordWrap
            lineHeight: 18; lineHeightMode: Text.FixedHeight
            text: "Проверяет LanguageTool — текст перевода уходит на его сервер. Без интернета — словарь на компьютере, только ошибки в словах. Свой словарь — в настройках «Перевод»."
        }
    }
}
