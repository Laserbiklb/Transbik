import QtQuick
import QtQuick.Controls.Basic
import Transbik

// Подсказка при наведении в стиле программы.
ToolTip {
    id: tip
    delay: 500
    topPadding: 6; bottomPadding: 6; leftPadding: 10; rightPadding: 10
    contentItem: TText { text: tip.text; size: 12 }
    background: Rectangle { color: "#3a3a3a"; radius: 7 }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.motion } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.motion } }
}
