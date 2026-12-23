import QtQuick

// Bouton Material 3 : plein, tonal, ou segment d'un groupe relie. Les coins se resserrent a l'appui.
Item {
    id: b
    property var c
    property bool clavier: false     // contour de focus seulement apres Tab
    property string texte
    property string icone
    property string genre: "plein"   // plein | tonal | segment
    property bool actif: false       // segment choisi
    property bool premier: false
    property bool dernier: false
    signal choisi

    readonly property bool grand: genre !== "segment"
    readonly property color fond: genre === "plein" ? c.primary : genre === "tonal" ? c.secondaryContainer : actif ? c.secondary : c.surfaceContainerHigh
    readonly property color encre: genre === "plein" ? c.onPrimary : genre === "tonal" ? c.onSecondaryContainer : actif ? c.onSecondary : c.onSurfaceVariant
    readonly property real pilule: height / 2
    readonly property real gauche: zone.pressed ? 12 : grand || actif || premier ? pilule : 8
    readonly property real droite: zone.pressed ? 12 : grand || actif || dernier ? pilule : 8

    implicitWidth: mesure.advanceWidth + 50 + (icone !== "" ? 32 : 0)
    implicitHeight: grand ? 64 : 48
    activeFocusOnTab: enabled
    Accessible.role: grand ? Accessible.Button : Accessible.RadioButton
    Accessible.name: texte
    Accessible.checked: actif
    Accessible.onPressAction: choisi()
    Keys.onReturnPressed: choisi()
    Keys.onEnterPressed: choisi()
    Keys.onSpacePressed: choisi()

    TextMetrics {
        id: mesure
        text: b.texte
        font: libelle.font
    }
    Rectangle {
        id: corps
        anchors.fill: parent
        color: b.enabled ? b.fond : Qt.alpha(b.c.onSurface, 0.1)
        topLeftRadius: b.gauche; bottomLeftRadius: b.gauche
        topRightRadius: b.droite; bottomRightRadius: b.droite
        Behavior on topLeftRadius { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        Behavior on bottomLeftRadius { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        Behavior on topRightRadius { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        Behavior on bottomRightRadius { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        Behavior on color { ColorAnimation { duration: 160 } }
        Rectangle { // calque d'etat
            anchors.fill: parent
            topLeftRadius: corps.topLeftRadius; bottomLeftRadius: corps.bottomLeftRadius
            topRightRadius: corps.topRightRadius; bottomRightRadius: corps.bottomRightRadius
            color: b.encre
            opacity: !b.enabled ? 0 : zone.pressed ? 0.1 : zone.containsMouse ? 0.08 : 0
            Behavior on opacity { NumberAnimation { duration: 100 } }
        }
    }
    Rectangle { // indicateur de focus
        anchors { fill: parent; margins: -5 }
        visible: b.activeFocus && b.clavier
        color: "transparent"
        radius: height / 2
        border { width: 3; color: b.c.secondary }
    }
    Row {
        anchors.centerIn: parent
        spacing: 8
        Text {
            visible: b.icone !== ""
            text: b.icone
            renderType: Text.NativeRendering
            anchors.verticalCenter: parent.verticalCenter
            font { family: "Material Symbols Rounded"; pixelSize: b.grand ? 26 : 20; variableAxes: { "FILL": 1 } }
            color: libelle.color
        }
        Text {
            id: libelle
            text: b.texte
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(mesure.advanceWidth + 2, b.width - 48 - (b.icone !== "" ? 34 : 0))
            elide: Text.ElideRight
            font { family: "Google Sans Flex"; pixelSize: b.genre === "plein" ? 20 : 15; weight: b.genre === "plein" ? 600 : 500 }
            color: b.enabled ? b.encre : Qt.alpha(b.c.onSurface, 0.38)
        }
    }
    MouseArea {
        id: zone
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: b.choisi()
    }
}
