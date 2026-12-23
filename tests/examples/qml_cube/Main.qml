import QtQuick
import VklCube

Window {
    id: window
    width: 480
    height: 420
    visible: true
    color: "#131313"
    title: qsTr("A rock cube and its shadow")

    property bool moving: true   // the test holds it still

    Cube {   // GlesCube or VulkanCube: whichever this program was built with
        id: cube
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
            bottom: caption.top
        }

        NumberAnimation on angle {
            from: 0
            to: 360
            duration: 8000
            loops: Animation.Infinite
            running: window.visible && window.moving
        }

        NumberAnimation on lightAngle {
            from: 360
            to: 0
            duration: 4000   // two rounds for each turn of the cube: it meets other faces
            loops: Animation.Infinite
            running: window.visible && window.moving
        }
    }

    Text {
        id: caption
        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: 16
        }
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: "#dddddd"
        font.pixelSize: 13
        text: cube.driver
    }
}
