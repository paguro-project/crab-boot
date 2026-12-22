// SPDX-License-Identifier: GPL-2.0
import QtQuick

// The boot log over the whole screen: everything crab-boot printed (and
// Qt's messages), following new lines while scrolled to the end. The
// arrows, Page Up/Down, the wheel and the trackpad scroll it; Esc, L or
// Close hides it.
FocusScope {
    id: view

    required property QtObject backend

    function close() {
        view.backend.logOpen = false
    }

    function scrollBy(dy) {
        const max = Math.max(0, list.contentHeight - list.height)
        list.contentY = Math.max(0, Math.min(max, list.contentY + dy))
    }

    Keys.onEscapePressed: view.close()
    Keys.onUpPressed: view.scrollBy(-list.lineHeight * 3)
    Keys.onDownPressed: view.scrollBy(list.lineHeight * 3)
    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_L) {
            view.close()
        } else if (event.key === Qt.Key_PageUp) {
            view.scrollBy(-list.height * 0.9)
        } else if (event.key === Qt.Key_PageDown) {
            view.scrollBy(list.height * 0.9)
        } else if (event.key === Qt.Key_Home) {
            list.positionViewAtBeginning()
        } else if (event.key === Qt.Key_End) {
            list.toEnd()
            list.follow = true
        } else {
            return
        }
        event.accepted = true
    }

    Rectangle {
        anchors.fill: parent
        color: "#070c16"
    }

    ListView {
        id: list

        readonly property real lineHeight: 17
        property bool follow: true
        property bool positioning: false

        anchors {
            fill: parent
            leftMargin: 32
            rightMargin: 32
            topMargin: 72
            bottomMargin: 24
        }
        clip: true
        model: view.backend.log
        reuseItems: true
        boundsBehavior: Flickable.StopAtBounds

        // After the view has laid the new rows out.
        function toEnd() {
            positioning = true
            positionViewAtEnd()
            positioning = false
        }

        onCountChanged: {
            if (follow)
                Qt.callLater(list.toEnd)
        }
        onContentYChanged: {
            if (!positioning)
                follow = atYEnd
        }
        Component.onCompleted: Qt.callLater(list.toEnd)

        delegate: Text {
            required property string line

            width: ListView.view.width
            height: list.lineHeight
            text: line
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: "#c9d1d9"
            font.family: "Fira Code"
            font.pixelSize: 12
            // As printed: no "0x" or "->" turned into symbols.
            font.features: { "calt": 0, "liga": 0 }
        }
    }

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 32
        anchors.verticalCenter: closeButton.verticalCenter
        text: qsTr("Boot log")
        color: "#ffffff"
        font.pixelSize: 20
        font.weight: Font.DemiBold
    }

    Text {
        anchors.right: closeButton.left
        anchors.rightMargin: 20
        anchors.verticalCenter: closeButton.verticalCenter
        text: list.follow ? qsTr("↑ ↓ scroll  ·  Esc close")
                          : qsTr("End: follow new lines  ·  Esc close")
        color: "#5c6675"
        font.pixelSize: 13
    }

    PillButton {
        id: closeButton
        anchors.right: parent.right
        anchors.rightMargin: 32
        anchors.top: parent.top
        anchors.topMargin: 20
        text: qsTr("Close")
        onClicked: view.close()
    }
}
