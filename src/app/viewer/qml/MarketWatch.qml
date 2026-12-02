import QtQuick
import QtQuick.Layouts

Rectangle {
    id: panel

    required property var player

    color: "#141922"
    radius: 6
    border.color: "#232b38"

    readonly property var columns: [
        { title: "Symbol", w: 0.27, align: Text.AlignLeft },
        { title: "Bid", w: 0.21, align: Text.AlignRight },
        { title: "Ask", w: 0.21, align: Text.AlignRight },
        { title: "Spread", w: 0.13, align: Text.AlignRight },
        { title: "Change", w: 0.18, align: Text.AlignRight }
    ]

    function tone(value) {
        return value > 0 ? "#4f8cf0" : value < 0 ? "#e0584b" : "#d8dde6"
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        Text {
            Layout.margins: 10
            text: "Market Watch"
            color: "#f2f4f8"
            font.pixelSize: 14
            font.bold: true
        }

        Row {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.preferredHeight: 24
            Repeater {
                model: panel.columns
                delegate: Text {
                    required property var modelData
                    width: (panel.width - 20) * modelData.w
                    height: 24
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: modelData.align
                    text: modelData.title
                    color: "#6c7686"
                    font.pixelSize: 11
                    font.capitalization: Font.AllUppercase
                }
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: panel.player.watch

            Text {
                anchors.centerIn: parent
                visible: list.count === 0
                text: "Add a symbol to start"
                color: "#4d5666"
                font.pixelSize: 13
            }

            delegate: Rectangle {
                id: item

                required property int index
                required property string symbol
                required property string bid
                required property string ask
                required property string spread
                required property string change
                required property int trend
                required property int direction
                required property bool live
                required property bool chosen

                width: ListView.view.width
                height: 28
                color: chosen ? "#26324a" : hover.hovered ? "#1b2230" : "transparent"

                HoverHandler { id: hover }
                TapHandler { onTapped: panel.player.select(item.index) }

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10

                    Row {
                        width: (panel.width - 20) * panel.columns[0].w
                        height: parent.height
                        spacing: 6
                        Text {
                            height: parent.height
                            verticalAlignment: Text.AlignVCenter
                            text: item.trend > 0 ? "▲" : item.trend < 0 ? "▼" : "▪"
                            color: item.trend > 0 ? "#4f8cf0" : item.trend < 0 ? "#e0584b" : "#586070"
                            font.pixelSize: 9
                        }
                        Text {
                            height: parent.height
                            verticalAlignment: Text.AlignVCenter
                            text: item.symbol
                            color: item.live ? "#f2f4f8" : "#e0a030"
                            font.pixelSize: 13
                            font.bold: true
                        }
                    }
                    Repeater {
                        model: [
                            { text: item.bid, w: panel.columns[1].w, tone: panel.tone(item.trend) },
                            { text: item.ask, w: panel.columns[2].w, tone: panel.tone(item.trend) },
                            { text: item.spread, w: panel.columns[3].w, tone: "#d8dde6" },
                            { text: item.change, w: panel.columns[4].w, tone: panel.tone(item.direction) }
                        ]
                        delegate: Text {
                            required property var modelData
                            width: (panel.width - 20) * modelData.w
                            height: 28
                            verticalAlignment: Text.AlignVCenter
                            horizontalAlignment: Text.AlignRight
                            text: modelData.text
                            color: modelData.tone
                            font.family: "monospace"
                            font.pixelSize: 12
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: "#232b38" }

        ColumnLayout {
            Layout.margins: 10
            spacing: 2
            Text {
                text: "Click a symbol to show its ladder"
                color: "#6c7686"
                font.pixelSize: 11
            }
            Text {
                text: "Change is since the capture began"
                color: "#6c7686"
                font.pixelSize: 11
            }
            Text {
                text: "Symbols: " + panel.player.symbolCount
                color: "#8791a3"
                font.pixelSize: 12
            }
        }
    }
}
