import QtQuick

// A pulsing dot (activity / "Thinking…" indicator).
//  smooth  (default): one continuous opacity animation. It keeps the window redrawing on every display frame while it runs.
//  stepped (experimental): the same curve, sampled ~10 times a second by a Timer. The window then redraws only when
//          something visible changes, which is a large CPU saving while the agent is busy.
Rectangle {
    id: dot
    property bool pulsing: false
    property bool stepped: false
    property real low: 0.25             // dimmest opacity
    property int halfPeriod: 650        // ms from bright to dim (and back)

    SequentialAnimation on opacity {
        loops: Animation.Infinite
        running: dot.pulsing && !dot.stepped
        NumberAnimation { to: dot.low; duration: dot.halfPeriod; easing.type: Easing.InOutSine }
        NumberAnimation { to: 1.0; duration: dot.halfPeriod; easing.type: Easing.InOutSine }
    }

    Timer {
        id: stepTimer
        interval: 100
        repeat: true
        running: dot.pulsing && dot.stepped
        property real phase: 0
        onTriggered: {
            phase = (phase + interval / (2 * dot.halfPeriod)) % 1
            // starts bright and follows a cosine between 1.0 and `low`, like the animation above
            dot.opacity = (1 + dot.low) / 2 + (1 - dot.low) / 2 * Math.cos(2 * Math.PI * phase)
        }
        onRunningChanged: if (!running) { phase = 0; dot.opacity = 1 }
    }
}
