// SPDX-License-Identifier: GPL-2.0
import QtQuick

// One boot entry: icon, title and where it was found.
Item {
    id: tile

    required property int index
    required property int kind
    required property string title
    required property string detail
    property bool selected: false

    signal activated()
    signal hovered()

    width: 240
    height: 260
    scale: selected ? 1.06 : 1.0

    Behavior on scale {
        NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
    }

    Rectangle {
        anchors.fill: parent
        radius: 18
        color: tile.selected ? "#1d2a44" : (pointer.containsMouse ? "#151f33" : "#0b1220")
        border.width: tile.selected ? 2 : 0
        border.color: "#5aa9ff"
    }

    Image {
        id: icon
        anchors.horizontalCenter: parent.horizontalCenter
        y: 20
        width: 128
        height: 128
        sourceSize: Qt.size(256, 256)
        source: tile.kind === 2 ? "qrc:/paguro/icons/macos.png" : "qrc:/paguro/icons/linux.png"
    }

    Text {
        id: titleText
        anchors.top: icon.bottom
        anchors.topMargin: 14
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width - 20
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        text: tile.title
        color: "#e6e6e6"
        font.pixelSize: 18
        font.weight: Font.Medium
    }

    Text {
        anchors.top: titleText.bottom
        anchors.topMargin: 4
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width - 20
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        maximumLineCount: 2
        elide: Text.ElideRight
        text: tile.detail
        color: "#9aa4b2"
        font.pixelSize: 13
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        onEntered: tile.hovered()
        onClicked: tile.activated()
    }
}
