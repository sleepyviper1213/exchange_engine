import QtQuick
import QtQuick.Layouts

Rectangle {
    id: pane

    required property var player

    color: "#141922"
    radius: 6
    border.color: "#232b38"

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        Row {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Repeater {
                model: [
                    { text: "Price", w: 0.38, align: Text.AlignLeft },
                    { text: "Size", w: 0.31, align: Text.AlignRight },
                    { text: "Cumulative", w: 0.31, align: Text.AlignRight }
                ]
                delegate: Text {
                    required property var modelData
                    width: (pane.width - 20) * modelData.w
                    height: 28
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: modelData.align
                    text: modelData.text
                    color: "#6c7686"
                    font.pixelSize: 11
                    font.capitalization: Font.AllUppercase
                }
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            interactive: false
            clip: true
            verticalLayoutDirection: ListView.BottomToTop
            model: pane.player.asks
            delegate: LadderRow { isBid: false }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: "#1b2230"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10

                Text {
                    text: pane.player.selectedName
                    color: "#8791a3"
                    font.pixelSize: 12
                    font.bold: true
                }
                Text {
                    text: pane.player.mid
                    color: "#f2f4f8"
                    font.family: "monospace"
                    font.pixelSize: 18
                    font.bold: true
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: "spread " + pane.player.spread
                    color: "#8791a3"
                    font.family: "monospace"
                    font.pixelSize: 12
                }
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            interactive: false
            clip: true
            model: pane.player.bids
            delegate: LadderRow { isBid: true }
        }
    }
}
