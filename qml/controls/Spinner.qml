import QtQuick
import Transbik

// Кружок «идёт работа»: светлое кольцо и синяя дуга, крутится
Item {
    id: root
    property real size: 13
    property color ring: "#33ffffff"
    property color arc: Theme.acc
    property real thickness: 2
    implicitWidth: size; implicitHeight: size
    Canvas {
        id: c
        anchors.fill: parent
        onPaint: {
            const g = getContext("2d")
            g.reset()
            const r = (root.size - root.thickness) / 2
            g.lineWidth = root.thickness
            g.strokeStyle = root.ring
            g.beginPath(); g.arc(root.size / 2, root.size / 2, r, 0, Math.PI * 2); g.stroke()
            g.strokeStyle = root.arc
            g.beginPath(); g.arc(root.size / 2, root.size / 2, r, -Math.PI / 2, 0); g.stroke()
        }
        RotationAnimator on rotation { from: 0; to: 360; duration: 800; loops: Animation.Infinite; running: root.visible }
    }
}
