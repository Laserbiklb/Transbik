import QtQuick
import Transbik

// Поле перевода фразы — в списке справа и в таблице всей главы.
// Пусто — «нет перевода» (жёлтый пунктир); «-» — «как в оригинале»; фразе не нужен перевод — «не переводится».
// Правка сохраняется, когда уходишь из поля. У звука одна строка: Enter — готово; у реплики Enter — новая строка,
// Ctrl+Enter — готово. Esc — вернуть как было. Tab / Shift+Tab — следующее и прошлое поле.
// Ошибки в переводе подчёркнуты волной (красная — орфография, оранжевая — грамматика и запятые);
// правая кнопка по такому слову — меню с вариантами (его показывает экран главы).
Item {
    id: root
    required property int n
    required property string ru
    required property string kind
    required property bool needs
    property bool selected: false    // выбранная фраза — синяя рамка
    property bool table: false       // в таблице: поле без фона, фон и рамка — только у выбранной и при правке
    property var errors: []          // ошибки в переводе: [{o, l, kind, what, fix, word}]
    property bool working: false     // фразу сейчас переводит модель — «переводится…»
    // правая кнопка по ошибке: err и точка на экране (для меню)
    signal spellMenu(var err, real sx, real sy)
    readonly property alias editing: edit.activeFocus
    readonly property bool missing: needs && ru.length === 0
    implicitHeight: Math.max(table ? 30 : 34, edit.implicitHeight + (table ? 12 : 16))
    function focusField() { if (needs) edit.forceActiveFocus() }
    // Tab / Shift+Tab: список сам переводит фокус к соседней фразе, которой нужен перевод
    signal tabbed(bool forward)
    // уйти из поля: фокус — окну, а не списку (иначе Tab и другие клавиши окна не срабатывают)
    function leave() {
        const top = root.Window.contentItem
        for (let p = edit; p && p !== top; p = p.parent)
            if (p.activeFocus) p.focus = false
    }

    Rectangle {
        anchors.fill: parent
        radius: root.table ? 7 : 8
        color: !root.table || root.selected || edit.activeFocus ? Theme.raised : "transparent"
    }
    // рамка — снаружи поля, как обводка в макете
    Rectangle {
        anchors.fill: parent; anchors.margins: -1.5
        radius: (root.table ? 7 : 8) + 1.5
        color: "transparent"
        border.width: 1.5; border.color: Theme.acc
        visible: root.needs && (root.selected || edit.activeFocus) && !(root.missing && !edit.activeFocus && !root.table)
    }
    DashedRect {
        anchors.fill: parent; anchors.margins: -1.5
        radius: (root.table ? 7 : 8) + 1.5
        color: Theme.warn
        dash: [1.2, 2.13]                 // как в макете: штрих 3 точки, промежуток 2 (подобрано по снимку)
        visible: root.missing && !edit.activeFocus && !root.working
    }
    // «Найти и заменить»: найденное подсвечено жёлтым (под текстом), пока текст в поле тот же
    Item {
        x: edit.x; y: edit.y
        readonly property var mark: Chapter.findMark
        visible: mark.n === root.n && !mark.original && edit.opacity === 1 && edit.text === root.ru
        Repeater {
            model: parent.visible ? root.waveSegments(parent.mark.o, parent.mark.l) : []
            Rectangle {
                required property var modelData
                x: modelData.x - 2; y: modelData.y + 1; width: modelData.w + 4; height: fm.height
                radius: 3; color: "#59f0b429"
            }
        }
    }
    TextEdit {
        id: edit
        x: 10; y: root.table ? 6 : 8
        width: parent.width - 20
        enabled: root.needs
        // поле без перевода тоже берёт фокус (Tab, щелчок) — поэтому прячется прозрачностью, а не visible
        visible: root.needs && !root.working
        readOnly: Chapter.busy           // пока идёт работа (перевод моделью), перевод не правится
        opacity: activeFocus || (root.ru.length > 0 && root.ru !== "-") ? 1 : 0
        text: root.ru
        font.family: Theme.font; font.pixelSize: 13; font.weight: Font.DemiBold
        color: Theme.text; selectionColor: "#734d94ff"; selectedTextColor: Theme.text
        wrapMode: TextEdit.Wrap
        selectByMouse: true
        // 18 точек на строку, как в макете
        topPadding: 1; bottomPadding: 1
        onActiveFocusChanged: {
            if (activeFocus) { if (Chapter.selected !== root.n) Chapter.selected = root.n; return }
            Chapter.setTranslation(root.n, text)
            text = Qt.binding(() => root.ru)
        }
        Keys.onPressed: (e) => {
            const enter = e.key === Qt.Key_Return || e.key === Qt.Key_Enter
            if (enter && (root.kind === "sfx" || (e.modifiers & Qt.ControlModifier))) { root.leave(); e.accepted = true; return }
            if (e.key === Qt.Key_Escape) { text = root.ru; root.leave(); e.accepted = true; return }
            if (e.key === Qt.Key_Tab || e.key === Qt.Key_Backtab) {
                root.tabbed(e.key === Qt.Key_Tab && !(e.modifiers & Qt.ShiftModifier))
                e.accepted = true
            }
        }
    }
    // Волна под ошибками — пока текст в поле тот же, что проверен (во время правки позиции уже не те)
    FontMetrics { id: fm; font: edit.font }
    function waveSegments(o, l) {
        const out = []
        if (l <= 0 || o + l > edit.length) return out
        let start = null, right = 0
        for (let i = o; i < o + l; ++i) {
            const r = edit.positionToRectangle(i), rn = edit.positionToRectangle(i + 1)
            const end = Math.abs(rn.y - r.y) < 1 ? rn.x : r.x + fm.advanceWidth(edit.text.charAt(i))
            if (start === null || Math.abs(r.y - start.y) >= 1) {
                if (start !== null) out.push({ x: start.x, y: start.y, w: right - start.x })
                start = r
            }
            right = end
        }
        if (start !== null) out.push({ x: start.x, y: start.y, w: right - start.x })
        return out
    }
    Item {
        x: edit.x; y: edit.y
        visible: edit.opacity === 1 && edit.text === root.ru
        Repeater {
            model: root.errors
            Item {
                id: err
                required property var modelData
                // пересчёт при смене ширины поля (строки переносятся иначе)
                readonly property var segs: { edit.width; edit.contentHeight; return root.waveSegments(modelData.o, modelData.l) }
                Repeater {
                    model: err.segs
                    Wave {
                        required property var modelData
                        x: modelData.x; y: modelData.y + fm.ascent + 2.5; width: modelData.w
                        color: err.modelData.kind === "spell" ? Theme.err : Theme.warn
                    }
                }
            }
        }
    }
    Row {
        visible: root.working
        x: 10; anchors.verticalCenter: parent.verticalCenter; spacing: 8
        Spinner { anchors.verticalCenter: parent.verticalCenter; size: 11 }
        TText { anchors.verticalCenter: parent.verticalCenter; text: "переводится…"; w: 500; color: Theme.dim }
    }
    // подписи вместо текста: нет перевода, как в оригинале, не переводится
    TText {
        x: 10; anchors.verticalCenter: parent.verticalCenter
        visible: edit.opacity === 0 && !root.working
        text: !root.needs ? "не переводится" : root.ru === "-" ? "как в оригинале" : "нет перевода"
        w: root.missing ? 500 : 600
        color: Theme.faint
    }
    MouseArea {
        anchors.fill: parent
        enabled: !edit.activeFocus
        cursorShape: root.needs ? Qt.IBeamCursor : Qt.ArrowCursor
        onClicked: { if (root.needs) edit.forceActiveFocus(); else Chapter.selected = root.n }
    }
    // правая кнопка по слову с ошибкой — меню вариантов; левая проходит к полю
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onPressed: (m) => {
            m.accepted = false
            if (edit.opacity !== 1 || edit.text !== root.ru) return
            const pos = edit.positionAt(m.x - edit.x, m.y - edit.y)
            for (const e of root.errors)
                if (pos >= e.o && pos <= e.o + e.l) {
                    const g = mapToGlobal(m.x, m.y)
                    m.accepted = true
                    root.spellMenu(e, g.x, g.y)
                    return
                }
        }
    }
}
