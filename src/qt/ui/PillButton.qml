// SPDX-License-Identifier: GPL-2.0
import QtQuick

// Small rounded button ("Continue", "Log").
Rectangle {
    id: button

    property alias text: label.text

    signal clicked()

    implicitWidth: label.implicitWidth + 56
    implicitHeight: 32
    radius: height / 2
    color: area.pressed ? "#3b4a66" : area.containsMouse ? "#34425c" : "#2a3650"

    Text {
        id: label
        anchors.centerIn: parent
        color: "#ffffff"
        font.pixelSize: 15
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        onClicked: button.clicked()
    }
}
