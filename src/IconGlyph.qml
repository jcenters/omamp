import QtQuick

// Crisp GPU-atlas vector icons rendered from inline SVG (zero OpenGL FBOs, zero JS repaints).
Item {
    id: root
    implicitWidth: size
    implicitHeight: size

    property string name: "play"
    property color color: theme.foreground
    property int size: 16

    function svgBody(n, c) {
        if (n === "play")
            return "<polygon points='6,3.5 18.8,12 6,20.5' fill='" + c + "'/>"
        if (n === "pause")
            return "<rect x='5.5' y='4' width='4.2' height='16' rx='1' fill='" + c + "'/><rect x='14.3' y='4' width='4.2' height='16' rx='1' fill='" + c + "'/>"
        if (n === "prev")
            return "<rect x='4.5' y='5' width='3' height='14' rx='0.8' fill='" + c + "'/><polygon points='19.5,5 8.8,12 19.5,19' fill='" + c + "'/>"
        if (n === "next")
            return "<polygon points='4.5,5 15.2,12 4.5,19' fill='" + c + "'/><rect x='16.5' y='5' width='3' height='14' rx='0.8' fill='" + c + "'/>"
        if (n === "shuffle")
            return "<path d='M4 7h4.5l7 10H20M4 17h4.5l7-10H20M17 4.5L20.5 7 17 9.5M17 14.5L20.5 17 17 19.5' fill='none' stroke='" + c + "' stroke-width='2.1' stroke-linecap='round' stroke-linejoin='round'/>"
        if (n === "repeat")
            return "<path d='M5 10.5V7h13M15.5 4.5L18.5 7l-3 2.5M19 13.5V17H6M8.5 14.5L5.5 17l3 2.5' fill='none' stroke='" + c + "' stroke-width='2.1' stroke-linecap='round' stroke-linejoin='round'/>"
        if (n === "repeat-one")
            return "<path d='M5 10.5V7h13M15.5 4.5L18.5 7l-3 2.5M19 13.5V17H6M8.5 14.5L5.5 17l3 2.5' fill='none' stroke='" + c + "' stroke-width='2.1' stroke-linecap='round' stroke-linejoin='round'/><rect x='11.1' y='9.5' width='1.9' height='5' fill='" + c + "'/>"
        if (n === "volume")
            return "<polygon points='3.5,9 8,9 13,4.5 13,19.5 8,15 3.5,15' fill='" + c + "'/><path d='M15.8 8.8a4.5 4.5 0 0 1 0 6.4M18.3 6.5a7.8 7.8 0 0 1 0 11' fill='none' stroke='" + c + "' stroke-width='2' stroke-linecap='round'/>"
        if (n === "mute")
            return "<polygon points='3.5,9 8,9 13,4.5 13,19.5 8,15 3.5,15' fill='" + c + "'/><path d='M16 9l5 6M21 9l-5 6' fill='none' stroke='" + c + "' stroke-width='2.1' stroke-linecap='round'/>"
        if (n === "playing-bars")
            return "<rect x='3' y='11' width='4.2' height='10' rx='1' fill='" + c + "'/><rect x='9.9' y='4' width='4.2' height='17' rx='1' fill='" + c + "'/><rect x='16.8' y='7.5' width='4.2' height='13.5' rx='1' fill='" + c + "'/>"
        if (n === "paused-bars")
            return "<rect x='3' y='15' width='4.2' height='6' rx='1' fill='" + c + "'/><rect x='9.9' y='12' width='4.2' height='9' rx='1' fill='" + c + "'/><rect x='16.8' y='14' width='4.2' height='7' rx='1' fill='" + c + "'/>"
        if (n === "mini")
            return "<rect x='3.5' y='4.5' width='17' height='15' rx='1.5' fill='none' stroke='" + c + "' stroke-width='2'/><rect x='6' y='13.5' width='12' height='3.8' rx='0.6' fill='" + c + "'/>"
        if (n === "expand")
            return "<rect x='3.5' y='4.5' width='17' height='15' rx='1.5' fill='none' stroke='" + c + "' stroke-width='2'/><rect x='6' y='7' width='5' height='10' rx='0.6' fill='" + c + "'/>"
        if (n === "music")
            return "<path d='M9 17V6l9-2v11' fill='none' stroke='" + c + "' stroke-width='2.2' stroke-linecap='round' stroke-linejoin='round'/><circle cx='7' cy='17.5' r='2.5' fill='" + c + "'/><circle cx='16' cy='15.5' r='2.5' fill='" + c + "'/>"
        if (n === "plus")
            return "<path d='M12 5v14M5 12h14' fill='none' stroke='" + c + "' stroke-width='2.2' stroke-linecap='round'/>"
        if (n === "settings")
            return "<path d='M4 8h16M4 16h16' fill='none' stroke='" + c + "' stroke-width='2' stroke-linecap='round'/><circle cx='9' cy='8' r='2.5' fill='" + c + "'/><circle cx='15' cy='16' r='2.5' fill='" + c + "'/>"
        if (n === "close")
            return "<path d='M6 6l12 12M18 6L6 18' fill='none' stroke='" + c + "' stroke-width='2.2' stroke-linecap='round'/>"
        return ""
    }

    Image {
        anchors.fill: parent
        smooth: true
        sourceSize: Qt.size(root.size * 2, root.size * 2)
        source: "data:image/svg+xml;utf8," + encodeURIComponent(
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
            + root.svgBody(root.name, root.color.toString())
            + "</svg>"
        )
    }
}
