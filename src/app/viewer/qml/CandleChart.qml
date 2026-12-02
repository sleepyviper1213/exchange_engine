import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: chart

    required property var candles
    required property int timeframe
    required property real bid
    required property real ask
    required property string title
    property int places: 2

    signal timeframeRequested(int seconds)

    readonly property int stride: 5
    readonly property int visibleSlots: 80
    readonly property var frames: [
        { label: "1s", seconds: 1 },
        { label: "5s", seconds: 5 },
        { label: "15s", seconds: 15 },
        { label: "1m", seconds: 60 },
        { label: "5m", seconds: 300 }
    ]
    readonly property int count: Math.floor(candles.length / stride)
    readonly property var lastBar: count > 0 ? {
        o: candles[(count - 1) * stride + 1],
        h: candles[(count - 1) * stride + 2],
        l: candles[(count - 1) * stride + 3],
        c: candles[(count - 1) * stride + 4]
    } : null

    color: "#141922"
    radius: 6
    border.color: "#232b38"

    onCandlesChanged: canvas.requestPaint()
    onBidChanged: canvas.requestPaint()
    onAskChanged: canvas.requestPaint()
    onWidthChanged: canvas.requestPaint()
    onHeightChanged: canvas.requestPaint()

    function format(value) {
        return value.toFixed(chart.places)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: chart.title === "" ? "Chart" : chart.title + ", mid"
                color: "#f2f4f8"
                font.pixelSize: 13
                font.bold: true
            }
            Text {
                visible: chart.lastBar !== null
                text: chart.lastBar === null ? "" :
                      "O " + chart.format(chart.lastBar.o) +
                      "  H " + chart.format(chart.lastBar.h) +
                      "  L " + chart.format(chart.lastBar.l) +
                      "  C " + chart.format(chart.lastBar.c)
                color: "#8791a3"
                font.family: "monospace"
                font.pixelSize: 12
            }
            Item { Layout.fillWidth: true }
            Row {
                spacing: 4
                Repeater {
                    model: chart.frames
                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool active: chart.timeframe === modelData.seconds
                        width: 36
                        height: 22
                        radius: 4
                        color: active ? "#26324a" : tap.pressed ? "#222b3b" : "transparent"
                        border.color: active ? "#4f8cf0" : "#2b3547"
                        Text {
                            anchors.centerIn: parent
                            text: modelData.label
                            color: active ? "#f2f4f8" : "#8791a3"
                            font.pixelSize: 11
                        }
                        TapHandler {
                            id: tap
                            onTapped: chart.timeframeRequested(modelData.seconds)
                        }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Text {
                anchors.centerIn: parent
                visible: chart.count === 0
                text: "No bars yet"
                color: "#4d5666"
                font.pixelSize: 13
            }

            Canvas {
                id: canvas
                anchors.fill: parent

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    const n = chart.count
                    if (n === 0) return

                    const bars = chart.candles
                    const tf = chart.timeframe
                    const axisWidth = 64
                    const plotWidth = width - axisWidth
                    const lastTime = bars[(n - 1) * chart.stride]
                    const firstTime = lastTime - (chart.visibleSlots - 1) * tf
                    const slotWidth = plotWidth / chart.visibleSlots

                    let lo = Infinity, hi = -Infinity
                    for (let i = 0; i < n; ++i) {
                        if (bars[i * chart.stride] < firstTime) continue
                        hi = Math.max(hi, bars[i * chart.stride + 2])
                        lo = Math.min(lo, bars[i * chart.stride + 3])
                    }
                    if (chart.bid > 0) { lo = Math.min(lo, chart.bid); hi = Math.max(hi, chart.bid) }
                    if (chart.ask > 0) { lo = Math.min(lo, chart.ask); hi = Math.max(hi, chart.ask) }
                    // A flat series would divide by zero; give it a visible band.
                    if (!(hi > lo)) { hi = lo + 1; lo = lo - 1 }
                    const pad = (hi - lo) * 0.06
                    hi += pad
                    lo -= pad
                    const y = v => height - ((v - lo) / (hi - lo)) * height

                    ctx.font = "11px monospace"
                    ctx.lineWidth = 1
                    for (let g = 0; g <= 4; ++g) {
                        const price = lo + (hi - lo) * g / 4
                        const gy = Math.round(y(price)) + 0.5
                        ctx.strokeStyle = "#1d2432"
                        ctx.beginPath()
                        ctx.moveTo(0, gy)
                        ctx.lineTo(plotWidth, gy)
                        ctx.stroke()
                        ctx.fillStyle = "#6c7686"
                        ctx.fillText(chart.format(price), plotWidth + 6, Math.min(height - 2, Math.max(10, gy + 4)))
                    }

                    for (let i = 0; i < n; ++i) {
                        const t = bars[i * chart.stride]
                        if (t < firstTime) continue
                        const o = bars[i * chart.stride + 1]
                        const h = bars[i * chart.stride + 2]
                        const l = bars[i * chart.stride + 3]
                        const c = bars[i * chart.stride + 4]
                        const slot = Math.round((t - firstTime) / tf)
                        const cx = slot * slotWidth + slotWidth / 2
                        const bodyWidth = Math.max(1, slotWidth * 0.64)
                        const up = c >= o
                        ctx.strokeStyle = ctx.fillStyle = up ? "#2e9e6b" : "#c8503c"

                        const wick = Math.round(cx) + 0.5
                        ctx.beginPath()
                        ctx.moveTo(wick, y(h))
                        ctx.lineTo(wick, y(l))
                        ctx.stroke()

                        const top = y(Math.max(o, c))
                        const bodyHeight = Math.max(1, Math.abs(y(o) - y(c)))
                        ctx.fillRect(cx - bodyWidth / 2, top, bodyWidth, bodyHeight)
                    }

                    // Ask above, bid below: the same two prices the readout shows.
                    ctx.setLineDash([4, 3])
                    if (chart.ask > 0) {
                        ctx.strokeStyle = "#4f8cf0"
                        ctx.beginPath()
                        ctx.moveTo(0, Math.round(y(chart.ask)) + 0.5)
                        ctx.lineTo(plotWidth, Math.round(y(chart.ask)) + 0.5)
                        ctx.stroke()
                    }
                    if (chart.bid > 0) {
                        ctx.strokeStyle = "#e0584b"
                        ctx.beginPath()
                        ctx.moveTo(0, Math.round(y(chart.bid)) + 0.5)
                        ctx.lineTo(plotWidth, Math.round(y(chart.bid)) + 0.5)
                        ctx.stroke()
                    }
                    ctx.setLineDash([])
                }
            }
        }
    }
}
