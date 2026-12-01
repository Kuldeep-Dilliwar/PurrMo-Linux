import QtQuick

QtObject {
    id: root
    property bool dark: false

    // Light Mode — Strawberry Milk & Blush Pink (exact Color.kt parity)
    // Dark Mode  — Velvet Berry (exact Color.kt parity)
    readonly property color background:               dark ? "#1B1116" : "#FFF8FA"
    readonly property color surface:                  dark ? "#1B1116" : "#FFF8FA"
    readonly property color surfaceContainerLowest:   dark ? "#1B1116" : "#FFFFFF"
    readonly property color surfaceContainerLow:      dark ? "#23161D" : "#FFF0F5"
    readonly property color surfaceContainer:         dark ? "#2C1C24" : "#FDE4EC"
    readonly property color surfaceContainerHigh:     dark ? "#38242E" : "#FAD2DF"
    readonly property color surfaceContainerHighest:  dark ? "#442C38" : "#F7C0D3"

    readonly property color primary:                  dark ? "#FF8FB8" : "#D84B7E"
    readonly property color inkOnPrimary:             dark ? "#56102C" : "#FFFFFF"
    readonly property color primaryContainer:         dark ? "#7B2347" : "#FFD8E6"
    readonly property color inkOnPrimaryContainer:    dark ? "#FFD8E6" : "#4D0A25"

    readonly property color secondary:                dark ? "#E0B4C7" : "#8E5B72"
    readonly property color inkOnSecondary:           dark ? "#56102C" : "#FFFFFF"
    readonly property color secondaryContainer:       dark ? "#563444" : "#F7DCE7"
    readonly property color inkOnSecondaryContainer:  dark ? "#FCEBF1" : "#3A1B2A"

    readonly property color tertiary:                 dark ? "#FFB59A" : "#E57A57"
    readonly property color inkOnTertiary:            dark ? "#461808" : "#FFFFFF"
    readonly property color tertiaryContainer:        dark ? "#6B2D19" : "#FFE0D4"
    readonly property color inkOnTertiaryContainer:   dark ? "#FFE0D4" : "#461808"

    readonly property color inkOnSurface:             dark ? "#FCEBF1" : "#361F2A"
    readonly property color inkOnSurfaceVariant:      dark ? "#D8B8C5" : "#6E4B5B"
    readonly property color outline:                  "#B98EA0"
    readonly property color outlineVariant:           dark ? "#533945" : "#F0C4D4"

    readonly property color error:                    dark ? "#FFB2BE" : "#C63653"
    readonly property color inkOnError:               dark ? "#56102C" : "#FFFFFF"
    readonly property color errorContainer:           dark ? "#6B1D2C" : "#FFD9DF"
    readonly property color inkOnErrorContainer:      dark ? "#FFD9DF" : "#4D0A25"

    readonly property string fontDisplay: "Fredoka Light"
    readonly property string fontBody: "Quicksand Light"

    function withAlpha(col, a) {
        return Qt.rgba(col.r, col.g, col.b, a)
    }
}
