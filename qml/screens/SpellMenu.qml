import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import Transbik

// Меню по правой кнопке на слове с ошибкой: вид ошибки, варианты исправления, «Пропустить это слово везде».
// Ширина 230, отступ 5, скругление 12, строки по 30 — как в макете SpellMenu. Сразу выбран первый пункт;
// стрелки и мышь меняют выбор, Enter — выполнить, Esc — закрыть.
Popup {
    id: root
    property int n: 0
    property var err: ({ o: 0, l: 0, what: "", fix: [], word: "" })
    property int current: 0                       // выбранный пункт: варианты, затем «Пропустить»
    readonly property int count: err.fix.length + 1
    function openAt(n, err, x, y) {
        root.n = n
        root.err = err
        root.current = 0
        const p = parent
        root.x = Math.max(4, Math.min(x, p.width - width - 4))
        root.y = Math.max(4, Math.min(y, p.height - (36 + 30 * (err.fix.length + 1) + (err.fix.length > 0 ? 9 : 0)) - 4))
        open()
    }
    function run(i) {
        close()
        if (i < err.fix.length) Chapter.applyFix(n, err.o, err.l, err.fix[i])
        else Chapter.ignoreWord(err.word)
    }
    width: 230
    padding: 5
    focus: true
    background: Rectangle {
        radius: 12; color: Theme.raised
        RectangularShadow { anchors.fill: parent; z: -1; offset.y: 18; blur: 44; radius: parent.radius; color: "#99000000" }
    }
    contentItem: Column {
        focus: true
        Keys.onUpPressed: root.current = (root.current + root.count - 1) % root.count
        Keys.onDownPressed: root.current = (root.current + 1) % root.count
        Keys.onReturnPressed: root.run(root.current)
        Keys.onEnterPressed: root.run(root.current)
        TText { leftPadding: 10; topPadding: 6; bottomPadding: 4; text: root.err.what.toUpperCase(); size: 11; w: 600; color: Theme.faint; font.letterSpacing: 0.55 }
        Repeater {
            model: root.err.fix
            Rectangle {
                id: fixRow
                required property string modelData
                required property int index
                width: root.width - 10; height: 30; radius: 6
                color: root.current === index ? "#294d94ff" : "transparent"
                TText { x: 10; width: parent.width - 20; height: 30; verticalAlignment: Text.AlignVCenter; text: fixRow.modelData; w: 700; elide: Text.ElideRight }
                MouseArea { anchors.fill: parent; hoverEnabled: true; onEntered: root.current = fixRow.index; onClicked: root.run(fixRow.index) }
            }
        }
        // черта с отступом 4 сверху и снизу и 6 по краям, как в макете
        Item { visible: root.err.fix.length > 0; width: root.width - 10; height: 9
            Rectangle { x: 6; y: 4; width: parent.width - 12; height: 1; color: Theme.line } }
        Rectangle {
            width: root.width - 10; height: 30; radius: 6
            color: root.current === root.count - 1 ? "#294d94ff" : "transparent"
            TText { x: 10; height: 30; verticalAlignment: Text.AlignVCenter; text: "Пропустить это слово везде" }
            MouseArea { anchors.fill: parent; hoverEnabled: true; onEntered: root.current = root.count - 1; onClicked: root.run(root.count - 1) }
        }
    }
}
