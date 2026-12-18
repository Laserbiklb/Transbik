import QtQuick
import Transbik

// Под полем «Предел веса»: что предел сделает с качеством (оценка по страницам главы — Chapter.estimateLimit).
// Без потерь — серым «Качество не страдает — все N стр. влезают в предел.»; немного хуже — жёлтым с точкой;
// заметно хуже — красным с точкой и «подними предел». Пока считается — «Проверяю, как сожмутся страницы…».
Row {
    id: root
    property var est: ({})
    property string prefix: ""              // «По открытой главе: »
    readonly property bool known: est.total !== undefined
    readonly property color c: !known ? Theme.faint : est.strong > 0 ? Theme.err : est.slight > 0 ? Theme.warn : Theme.faint
    spacing: 8
    Rectangle { visible: root.known && (root.est.strong > 0 || root.est.slight > 0); y: 6; width: 6; height: 6; radius: 3; color: root.c }
    TText {
        width: root.width - 14
        wrapMode: Text.WordWrap; size: 12; color: root.c
        lineHeight: 1.5 * 12; lineHeightMode: Text.FixedHeight
        readonly property string s: !root.known ? "Проверяю, как сожмутся страницы…"
            : root.est.strong > 0 ? root.prefix + "качество сильно упадёт на " + root.est.strong + " стр. из " + root.est.total + " — подними предел."
            : root.est.slight > 0 ? root.prefix + "качество немного упадёт на " + root.est.slight + " стр. из " + root.est.total + "."
            : "Качество не страдает — все " + root.est.total + " стр. влезают в предел."
        text: s.charAt(0).toUpperCase() + s.slice(1)
    }
}
