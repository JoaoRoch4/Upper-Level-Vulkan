import QtQuick
import VklCube

Window {
    id: window
    width: 360
    height: 420
    visible: true
    color: "#131313"
    title: qsTr("A cube on OpenGL ES")

    GlesCube {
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
            duration: 4000
            loops: Animation.Infinite
            running: window.visible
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
