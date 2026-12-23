// SPDX-License-Identifier: GPL-2.0
import QtQuick

// The boot menu screen: logo, the entries, notices and the footer.
FocusScope {
    id: menu

    required property QtObject backend
    property int current: 0
    property string localNotice: ""

    readonly property int count: menu.backend.entries.length

    function activate(i) {
        if (i < 0 || i >= menu.count)
            return;
        const e = menu.backend.entries[i];
        if (e.kind === 2 && e.picker) {
            menu.localNotice = qsTr("macOS starts from Apple's startup picker: shut down, then press and hold the power button until Startup Options appear.");
            return;
        }
        menu.localNotice = "";
        menu.backend.boot(i);
    }

    Connections {
        target: menu.backend
        function onBootErrorChanged() {
            menu.localNotice = "";
        }
    }

    Keys.onLeftPressed: menu.current = Math.max(0, menu.current - 1)
    Keys.onRightPressed: menu.current = Math.min(menu.count - 1, menu.current + 1)
    Keys.onReturnPressed: menu.activate(menu.current)
    Keys.onEnterPressed: menu.activate(menu.current)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_L) {
            menu.backend.toggleLog();
            event.accepted = true;
        } else if (event.key === Qt.Key_R) {
            menu.localNotice = "";
            menu.backend.rescan();
            menu.current = Math.min(menu.current, Math.max(0, menu.count - 1));
            event.accepted = true;
        }
    }

    Image {
        id: logo
        anchors.horizontalCenter: parent.horizontalCenter
        y: parent.height * 0.12
        height: 120
        fillMode: Image.PreserveAspectFit
        sourceSize.height: 240
        source: "qrc:/paguro/paguro-logo.png"
    }

    Row {
        id: tiles
        anchors.centerIn: parent
        spacing: 40
        // Dimmed while R scans: the list is about to change.
        opacity: menu.backend.scanning ? 0.4 : 1.0

        Repeater {
            model: menu.backend.entries

            delegate: EntryTile {
                required property var modelData
                kind: modelData.kind
                title: modelData.title
                detail: modelData.detail
                selected: index === menu.current
                onHovered: menu.current = index
                onActivated: {
                    menu.current = index;
                    menu.activate(index);
                }
            }
        }
    }

    PillButton {
        id: continueButton
        text: qsTr("Continue")
        anchors.top: tiles.bottom
        anchors.topMargin: 28
        anchors.horizontalCenter: parent.horizontalCenter
        onClicked: menu.activate(menu.current)
    }

    Column {
        anchors.top: continueButton.bottom
        anchors.topMargin: 24
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - 80, 900)
        spacing: 6

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            // A scan running (R) first; then the latest local action; a
            // failed start clears that (Connections above) so its error
            // shows.
            text: menu.backend.scanning ? qsTr("Searching for devices…")
                : menu.localNotice !== "" ? menu.localNotice
                : menu.backend.bootError !== "" ? menu.backend.bootError
                : menu.backend.notice
            color: menu.backend.scanning ? "#5aa9ff"
                 : menu.localNotice === "" && menu.backend.bootError !== "" ? "#ffb454"
                 : "#e6e6e6"
            font.pixelSize: 16
            font.weight: menu.backend.scanning ? Font.DemiBold : Font.Normal
        }

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            visible: text !== ""
            text: menu.backend.scanning ? menu.backend.scanDetail
                : menu.localNotice !== "" ? ""
                : menu.backend.bootError !== "" ? menu.backend.bootErrorDetail
                : menu.backend.hint
            color: "#9aa4b2"
            font.pixelSize: 14
        }
    }

    Text {
        id: footer
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        anchors.horizontalCenter: parent.horizontalCenter
        text: qsTr("%1  ·  ← → choose  ·  Enter start  ·  R rescan  ·  L log  ·  Qt Quick %2").arg(menu.backend.version).arg(menu.backend.qtVersion)
        color: "#5c6675"
        font.pixelSize: 13
    }

    // Power off, top right: no need to hold the power button.
    Rectangle {
        id: powerButton
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 24
        width: 28
        height: 28
        radius: width / 2
        color: powerArea.pressed ? "#7a2f2f" : powerArea.containsMouse ? "#5c2a2a" : "#2a3650"

        Image {
            anchors.centerIn: parent
            width: 20
            height: 20
            sourceSize.width: 28
            sourceSize.height: 28
            source: "qrc:/paguro/icons/power.png"
        }

        MouseArea {
            id: powerArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: menu.backend.powerOff()
        }
    }

    // The boot log, bottom right.
    PillButton {
        anchors.right: parent.right
        anchors.rightMargin: 24
        anchors.verticalCenter: footer.verticalCenter
        text: qsTr("Log")
        onClicked: menu.backend.toggleLog()
    }
}
