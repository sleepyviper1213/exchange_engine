import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Exchange.Viewer

ApplicationWindow {
    id: window

    width: 1180
    height: 760
    minimumWidth: 1100
    minimumHeight: 620
    visible: true
    title: "Exchange viewer (read-only)"
    color: "#0e1218"

    CapturePlayer { id: player }

    property url captureUrl
    property url snapshotUrl

    function addSymbol() {
        if (player.addSymbol(symbolName.text, captureUrl, snapshotUrl,
                             pricePlaces.value, qtyPlaces.value)) {
            captureUrl = ""
            snapshotUrl = ""
            symbolName.text = ""
        }
    }

    FileDialog {
        id: captureDialog
        title: "Depth capture (JSONL)"
        nameFilters: ["JSONL (*.jsonl)", "All files (*)"]
        onAccepted: {
            window.captureUrl = selectedFile
            if (symbolName.text === "") {
                const file = selectedFile.toString().split("/").pop()
                symbolName.text = file.replace(/\.[^.]*$/, "").toUpperCase()
            }
        }
    }

    FileDialog {
        id: snapshotDialog
        title: "REST depth snapshot (JSON)"
        nameFilters: ["JSON (*.json)", "All files (*)"]
        onAccepted: window.snapshotUrl = selectedFile
    }

    component Pill: Button {
        id: pill
        implicitHeight: 32
        contentItem: Text {
            text: pill.text
            color: pill.enabled ? "#f2f4f8" : "#586070"
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: 5
            color: pill.down ? "#2b3547" : pill.hovered ? "#222b3b" : "#1b2230"
            border.color: "#2b3547"
        }
    }

    component PathField: RowLayout {
        id: field
        property string label
        property url path
        signal browse
        spacing: 8

        Text {
            Layout.preferredWidth: 70
            text: field.label
            color: "#6c7686"
            font.pixelSize: 12
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 32
            radius: 5
            color: "#141922"
            border.color: "#232b38"
            Text {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideLeft
                text: field.path.toString() === "" ? "not chosen" : field.path.toString().replace("file:///", "")
                color: field.path.toString() === "" ? "#4d5666" : "#d8dde6"
                font.pixelSize: 12
            }
        }
        Pill { text: "Browse"; onClicked: field.browse() }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                PathField {
                    Layout.fillWidth: true
                    label: "Capture"
                    path: window.captureUrl
                    onBrowse: captureDialog.open()
                }
                PathField {
                    Layout.fillWidth: true
                    label: "Snapshot"
                    path: window.snapshotUrl
                    onBrowse: snapshotDialog.open()
                }
            }

            ColumnLayout {
                spacing: 8
                RowLayout {
                    Text { text: "Name"; color: "#6c7686"; font.pixelSize: 12 }
                    TextField { id: symbolName; Layout.preferredWidth: 120; placeholderText: "BTCUSDT" }
                }
                RowLayout {
                    Text { text: "Price places"; color: "#6c7686"; font.pixelSize: 12 }
                    SpinBox { id: pricePlaces; from: 0; to: 10; value: 2; editable: true }
                }
                RowLayout {
                    Text { text: "Size places"; color: "#6c7686"; font.pixelSize: 12 }
                    SpinBox { id: qtyPlaces; from: 0; to: 10; value: 2; editable: true }
                }
            }

            ColumnLayout {
                spacing: 8
                Pill {
                    text: "Add symbol"
                    enabled: symbolName.text !== "" && window.captureUrl.toString() !== "" && window.snapshotUrl.toString() !== ""
                    onClicked: window.addSymbol()
                }
                Pill {
                    text: "Clear all"
                    enabled: player.loaded
                    onClicked: player.clear()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: player.error !== ""
            implicitHeight: 34
            radius: 5
            color: "#3a2220"
            Text {
                anchors.fill: parent
                anchors.leftMargin: 10
                verticalAlignment: Text.AlignVCenter
                text: player.error
                color: "#f0b4a8"
                font.pixelSize: 13
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12

            MarketWatch {
                Layout.preferredWidth: 380
                Layout.fillHeight: true
                player: player
            }

            LadderPane {
                Layout.preferredWidth: 360
                Layout.fillHeight: true
                player: player
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 12

                QuoteBox {
                    Layout.fillWidth: true
                    bid: player.bestBid
                    ask: player.bestAsk
                    name: player.selectedName
                    trend: player.trend
                }
                CandleChart {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    candles: player.candles
                    timeframe: player.timeframe
                    bid: player.bidValue
                    ask: player.askValue
                    title: player.selectedName
                    places: player.bestBid.indexOf(".") < 0 ? 0 : player.bestBid.length - player.bestBid.indexOf(".") - 1
                    onTimeframeRequested: seconds => player.timeframe = seconds
                }
                StatsPanel {
                    Layout.fillWidth: true
                    player: player
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Pill { text: "Rewind"; enabled: player.loaded; onClicked: player.rewind() }
            Pill {
                text: player.playing ? "Pause" : "Play"
                enabled: player.loaded
                onClicked: player.playing ? player.pause() : player.play()
            }
            Pill { text: "Step"; enabled: player.loaded && !player.playing; onClicked: player.step() }

            ComboBox {
                id: speedBox
                enabled: player.loaded
                model: ["0.25x", "0.5x", "1x", "2x", "4x", "16x", "64x"]
                currentIndex: 2
                onActivated: player.speed = parseFloat(currentText)
            }

            ProgressBar {
                Layout.fillWidth: true
                value: player.progress
            }

            Text {
                text: player.finished ? "End of capture" : Math.round(player.progress * 100) + "%"
                color: "#8791a3"
                font.pixelSize: 12
            }
        }

        Text {
            Layout.fillWidth: true
            text: "Replay · read-only · " + player.symbolCount + " symbol" + (player.symbolCount === 1 ? "" : "s")
                  + " · " + player.speed + "x · bars are the mid price, built from depth"
            color: "#6c7686"
            font.pixelSize: 11
        }
    }
}
