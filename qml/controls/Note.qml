import QtQuick
import Transbik

// Пояснение мелким серым текстом.
TText {
    width: parent ? parent.width : 0
    wrapMode: Text.WordWrap
    size: 12
    lineHeight: 18; lineHeightMode: Text.FixedHeight
    color: Theme.faint
}
