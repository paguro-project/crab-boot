// SPDX-License-Identifier: GPL-2.0
import QtQuick

// Thin rounded bar; value 0..1, or below 0 while the amount is unknown
// (a short segment then sits at the start).
Rectangle {
    id: bar

    property real value: 0
    property bool failed: false

    implicitWidth: 360
    implicitHeight: 6
    radius: height / 2
    color: "#253149"

    Rectangle {
        height: parent.height
        radius: parent.radius
        width: bar.value < 0 ? parent.width * 0.12
                             : Math.max(height, parent.width * Math.min(1, bar.value))
        color: bar.failed ? "#e5484d" : "#5aa9ff"
    }
}
