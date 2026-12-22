// SPDX-License-Identifier: GPL-2.0
import QtQuick

// While crab-boot's stages run: logo, name, version, progress and the
// stage, with what it is doing under it. A failed stage stays in red.
FocusScope {
    id: screen

    required property QtObject backend

    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_L) {
            screen.backend.toggleLog()
            event.accepted = true
        }
    }

    Column {
        anchors.centerIn: parent
        spacing: 14

        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            height: 160
            fillMode: Image.PreserveAspectFit
            sourceSize.height: 320
            source: "qrc:/paguro/paguro-logo.png"
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("crab-boot")
            color: "#ffffff"
            font.pixelSize: 34
            font.weight: Font.DemiBold
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: screen.backend.version
            color: "#9aa4b2"
            font.pixelSize: 14
        }

        Item {
            width: 1
            height: 18
        }

        BootProgressBar {
            anchors.horizontalCenter: parent.horizontalCenter
            value: screen.backend.percent / 100
            failed: screen.backend.failed
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: screen.backend.stepTitle
            color: screen.backend.failed ? "#ff8a8d" : "#e6e6e6"
            font.pixelSize: 16
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(screen.width - 80, 700)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: screen.backend.stepDetail
            color: "#7d8796"
            font.pixelSize: 13
        }
    }

    Text {
        id: footer
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        anchors.horizontalCenter: parent.horizontalCenter
        text: screen.backend.failed
              ? qsTr("L: boot log  ·  hold the power button to shut down.")
              : qsTr("Qt Quick %1").arg(screen.backend.qtVersion)
        color: "#5c6675"
        font.pixelSize: 13
    }

    // The boot log, bottom right.
    PillButton {
        anchors.right: parent.right
        anchors.rightMargin: 24
        anchors.verticalCenter: footer.verticalCenter
        text: qsTr("Log")
        onClicked: screen.backend.toggleLog()
    }
}
