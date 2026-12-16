import QtQuick
import Transbik

// Текст программы: Inter 13, основной цвет. w — насыщенность как в макете (400…800).
Text {
    property int size: 13
    property int w: 400
    color: Theme.text
    font.family: Theme.font
    font.pixelSize: size
    font.weight: w
    textFormat: Text.PlainText
    renderType: Text.QtRendering
}
