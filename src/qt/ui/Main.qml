// SPDX-License-Identifier: GPL-2.0
import QtQuick

// The whole screen: the boot stages, the menu, then the kernel loading;
// the boot log over them on demand.
Window {
    id: root

    required property QtObject backend

    visibility: Window.FullScreen
    visible: true
    color: "#000000" // "#0b1220"
    title: qsTr("Paguro")

    Loader {
        anchors.fill: parent
        active: root.backend.phase === "boot"
        focus: active && !root.backend.logOpen
        sourceComponent: BootScreen {
            backend: root.backend
            focus: true
        }
    }

    // Kept while a kernel loads: a failed start comes back to it as it was.
    BootMenu {
        anchors.fill: parent
        backend: root.backend
        visible: root.backend.phase === "menu"
        focus: visible && !root.backend.logOpen
    }

    Loader {
        anchors.fill: parent
        active: root.backend.phase === "loading"
        sourceComponent: LoadingScreen {
            backend: root.backend
        }
    }

    // Over every phase: "Log", L, or "-v" in the boot arguments.
    Loader {
        anchors.fill: parent
        active: root.backend.logOpen
        focus: active
        sourceComponent: LogView {
            backend: root.backend
            focus: true
        }
    }
}
