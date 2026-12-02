import QtQuick
import QtQuick.Layouts

Rectangle {
    id: box

    required property string bid
    required property string ask
    required property string name
    required property int trend

    color: "#141922"
    radius: 6
    border.color: "#232b38"
    implicitHeight: 74

    component Quote: ColumnLayout {
        id: quote
        property string label
        property string value
        property color tone
        spacing: 0

        Text {
            text: quote.label
            color: "#6c7686"
            font.pixelSize: 11
            font.letterSpacing: 1
        }
        Text {
            textFormat: Text.RichText
            text: quote.value.length > 1
                  ? quote.value.slice(0, -1) + "<sup>" + quote.value.slice(-1) + "</sup>"
                  : quote.value
            color: quote.tone
            font.family: "monospace"
            font.pixelSize: 26
            font.bold: true
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        spacing: 28

        Quote {
            label: "BID"
            value: box.bid
            tone: "#e0584b"
        }
        Quote {
            label: "ASK"
            value: box.ask
            tone: "#4f8cf0"
        }
        Item { Layout.fillWidth: true }
        ColumnLayout {
            spacing: 2
            Text {
                Layout.alignment: Qt.AlignRight
                text: box.name
                color: "#f2f4f8"
                font.pixelSize: 15
                font.bold: true
            }
            Text {
                Layout.alignment: Qt.AlignRight
                text: box.trend > 0 ? "▲ last move up" : box.trend < 0 ? "▼ last move down" : "no move yet"
                color: "#6c7686"
                font.pixelSize: 11
            }
        }
    }
}
