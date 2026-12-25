import QtQuick
import VklConfetti

Window {
    id: window
    width: 480
    height: 720
    visible: true
    color: "#131313"
    title: qsTr("A stone cube under falling confetti")

    property bool moving: true   // the test moves it itself

    ConfettiCube {
        id: cube
        anchors.fill: parent

        FrameAnimation {
            running: window.visible && window.moving && cube.ready
            onTriggered: cube.advance(frameTime)
        }

        // The first finger stops the cube, before it moves
        PointHandler {
            onActiveChanged: {
                if (active) cube.grab()
                else cube.letGo()
            }
        }

        DragHandler {
            target: null
            maximumPointCount: 1
            dragThreshold: 2
            onTranslationChanged: function(delta: vector2d) { cube.turnBy(delta.x, delta.y) }
        }

        PinchHandler {
            target: null
            onScaleChanged: function(delta: real) { cube.pinchBy(delta, 0) }
            onRotationChanged: function(delta: real) { cube.pinchBy(1, delta) }
            onTranslationChanged: function(delta: vector2d) { cube.turnBy(delta.x, delta.y) }
        }

        WheelHandler {   // a mouse has no pinch
            target: null
            onWheel: function(event: WheelEvent) { cube.pinchBy(Math.pow(1.1, event.angleDelta.y / 120), 0) }
        }

        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: cube.night = !cube.night
        }

        TapHandler {
            acceptedButtons: Qt.LeftButton
            onDoubleTapped: cube.glass = !cube.glass
        }
    }

    Text {
        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: 16
        }
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: "white"
        style: Text.Raised
        styleColor: "#80121212"
        font.pixelSize: 13
        text: cube.broken !== "" ? cube.broken
                                 : qsTr("Drag to turn, pinch or scroll to come closer, right click for day or night, double click for glass or stone") + "\n" + cube.driver
    }
}
