// 设备图标先显示平台轮廓；自定义图片解码完成后替换，加载期间节点仍可辨认。
import QtQuick

Item {
    id: icon
    property string platform: "unknown"
    property url customIcon
    property color ink: palette.windowText
    readonly property string symbol: ["windows", "linux", "android"].includes(platform) ? platform : "device"
    implicitWidth: 32
    implicitHeight: 32
    Glyph {
        anchors.fill: parent
        visible: picture.status !== Image.Ready
        symbol: icon.symbol
        ink: icon.ink
    }
    Image {
        id: picture
        objectName: "customDevicePicture"
        anchors.fill: parent
        visible: status === Image.Ready
        source: icon.customIcon
        sourceSize: Qt.size(Math.ceil(icon.width * Screen.devicePixelRatio), Math.ceil(icon.height * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        mipmap: true
    }
}
