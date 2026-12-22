// SPDX-License-Identifier: GPL-2.0
import QtQuick

// While the chosen kernel, its device tree and initrd are read from the
// drive, then "Starting ..." just before crab-boot hands over to it.
Rectangle {
    id: screen

    required property QtObject backend

    color: "#0b1220"

    Column {
        anchors.centerIn: parent
        spacing: 14

        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            height: 120
            fillMode: Image.PreserveAspectFit
            sourceSize.height: 240
            source: "qrc:/paguro/paguro-logo.png"
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: screen.backend.loadNotice !== "" ? screen.backend.loadNotice
                  : qsTr("Loading %1").arg(screen.backend.loadTitle)
            color: "#ffffff"
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }

        Item {
            width: 1
            height: 8
        }

        BootProgressBar {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 420
            value: screen.backend.loadNotice !== "" ? 1 : screen.backend.loadProgress
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(screen.width - 80, 760)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideMiddle
            text: screen.backend.loadNotice !== "" ? screen.backend.loadNoticeDetail
                  : screen.backend.loadDetail
            color: "#7d8796"
            font.pixelSize: 13
        }
    }
}
