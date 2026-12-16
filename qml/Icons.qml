pragma Singleton
import QtQuick

// Иконки из утверждённого макета: тонкий контур, поле 24×24.
QtObject {
    readonly property string check: "M5 12.5 L10 17 L19 7"
    readonly property string down: "M7 10 L12 15 L17 10"
    readonly property string play: "M8 5.5 L18.5 12 L8 18.5 Z"
    readonly property string redo: "M20 11 A8 8 0 1 0 17.7 16.7 M20 5 L20 11 L14 11"
    readonly property string home: "M4 11 L12 4 L20 11 M6 9.5 L6 20 L18 20 L18 9.5"
    readonly property string dots: "M5 12 L5.01 12 M12 12 L12.01 12 M19 12 L19.01 12"
    readonly property string minus: "M5 12 L19 12"
    readonly property string plus: "M12 5 L12 19 M5 12 L19 12"
    readonly property string close: "M6 6 L18 18 M18 6 L6 18"
    readonly property string max: "M6 6 L18 6 L18 18 L6 18 Z"
    readonly property string warn: "M12 4 L21 19.5 L3 19.5 Z M12 10 L12 14 M12 16.8 L12 16.9"
    readonly property string bubble: "M12 5 C17 5 20.5 7.8 20.5 11.3 C20.5 14.8 17 17.6 12 17.6 C11 17.6 10.1 17.5 9.2 17.3 L5.5 19.8 L6.4 16.1 C4.6 14.9 3.5 13.2 3.5 11.3 C3.5 7.8 7 5 12 5 Z"
    readonly property string boom: "M12 3 L14 8.5 L19.5 6.5 L16.5 11.5 L21 14.5 L15 15 L14.5 21 L11 16.5 L6.5 20 L7.5 14.5 L3 12 L8.5 10 L6.5 4.5 L11 8 Z"
    readonly property string stop: "M7 7 L17 7 L17 17 L7 17 Z"
    readonly property string msg: "M5 5.5 L19 5.5 L19 16 L10 16 L5.5 19.5 L5.5 5.5"
    readonly property string folder: "M3.5 7 L9.5 7 L11.5 9 L20.5 9 L20.5 18.5 L3.5 18.5 Z"
    readonly property string al: "M4 6 L20 6 M4 10 L14 10 M4 14 L20 14 M4 18 L12 18"
    readonly property string ac: "M4 6 L20 6 M7 10 L17 10 M4 14 L20 14 M8 18 L16 18"
    readonly property string ar: "M4 6 L20 6 M10 10 L20 10 M4 14 L20 14 M12 18 L20 18"
    readonly property string undo: "M9 5 L4 10 L9 15 M4 10 L14.5 10 C17.5 10 20 12.5 20 15.5 C20 18.5 17.5 21 14.5 21 L10 21"
    readonly property string gpu: "M4 7 L20 7 L20 17 L4 17 Z M8 11 L8 13 M12 11 L12 13 M16 11 L16 13"
    readonly property string settings: "M4 7 L6.4 7 M11.6 7 L20 7 M4 17 L12.4 17 M17.6 17 L20 17 M9 4.4 C10.4 4.4 11.6 5.6 11.6 7 C11.6 8.4 10.4 9.6 9 9.6 C7.6 9.6 6.4 8.4 6.4 7 C6.4 5.6 7.6 4.4 9 4.4 Z M15 14.4 C16.4 14.4 17.6 15.6 17.6 17 C17.6 18.4 16.4 19.6 15 19.6 C13.6 19.6 12.4 18.4 12.4 17 C12.4 15.6 13.6 14.4 15 14.4 Z"
    readonly property string restore: "M6 9 L15 9 L15 18 L6 18 Z M9 9 L9 6 L18 6 L18 15 L15 15"
    readonly property string back: "M15 6 L9 12 L15 18"
}
