import QtQuick

Item {
    id: row

    required property string price
    required property string qty
    required property string cumulative
    required property real share
    required property bool filled
    property bool isBid: true

    readonly property color tone: isBid ? "#2e9e6b" : "#c8503c"

    width: ListView.view ? ListView.view.width : 0
    height: 24

    Rectangle {
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        height: parent.height - 4
        width: row.filled ? Math.max(2, row.share * (row.width - 8)) : 0
        color: row.tone
        opacity: 0.28
        Behavior on width { NumberAnimation { duration: 90 } }
    }

    Row {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        visible: row.filled

        Text {
            width: parent.width * 0.38
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            text: row.price
            color: row.tone
            font.family: "monospace"
            font.pixelSize: 13
            font.bold: true
        }
        Text {
            width: parent.width * 0.31
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            text: row.qty
            color: "#d8dde6"
            font.family: "monospace"
            font.pixelSize: 13
        }
        Text {
            width: parent.width * 0.31
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            text: row.cumulative
            color: "#8791a3"
            font.family: "monospace"
            font.pixelSize: 13
        }
    }
}
