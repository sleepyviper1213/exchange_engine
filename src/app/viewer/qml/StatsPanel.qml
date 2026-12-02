import QtQuick
import QtQuick.Layouts

Rectangle {
    id: panel

    required property var player

    color: "#141922"
    radius: 6
    border.color: "#232b38"
    implicitHeight: grid.implicitHeight + 28

    component Stat: RowLayout {
        id: stat
        property string label
        property string value
        property bool warn: false
        Layout.fillWidth: true

        Text {
            text: stat.label
            color: "#6c7686"
            font.pixelSize: 12
        }
        Item { Layout.fillWidth: true }
        Text {
            text: stat.value
            color: stat.warn ? "#e0a030" : "#d8dde6"
            font.family: "monospace"
            font.pixelSize: 13
        }
    }

    ColumnLayout {
        id: grid
        anchors.fill: parent
        anchors.margins: 14
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Rectangle {
                width: 10
                height: 10
                radius: 5
                color: panel.player.live ? "#2e9e6b" : "#e0a030"
            }
            Text {
                text: panel.player.live ? "In sequence" : "Waiting for a snapshot"
                color: "#f2f4f8"
                font.pixelSize: 14
                font.bold: true
            }
        }

        Stat { label: "Event time (UTC)"; value: panel.player.eventTime }
        Stat { label: "Sequence"; value: panel.player.sequence }
        Stat { label: "Best bid"; value: panel.player.bestBid }
        Stat { label: "Best ask"; value: panel.player.bestAsk }

        Rectangle { Layout.fillWidth: true; height: 1; color: "#232b38" }

        Stat { label: "Applied"; value: panel.player.applied }
        Stat { label: "Discarded (pre-snapshot)"; value: panel.player.discarded }
        Stat { label: "Buffered"; value: panel.player.buffered }
        Stat { label: "Gaps"; value: panel.player.gaps; warn: panel.player.gaps > 0 }
        Stat { label: "Crossed books"; value: panel.player.crosses; warn: panel.player.crosses > 0 }
        Stat { label: "Malformed lines"; value: panel.player.malformed; warn: panel.player.malformed > 0 }
    }
}
