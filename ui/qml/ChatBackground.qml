// 会话和主题预览共用的背景层。父项绘制底色，图片按可见区域等比裁切。
import QtQuick
import QtQuick.Effects

Item {
    id: backdrop
    property url source
    property real imageOpacity: 0.3
    property real blurPercent: 0
    readonly property bool ready: picture.status === Image.Ready
    readonly property bool hasBlur: source.toString().length > 0 && blurPercent > 0
    readonly property bool softwareBlur: hasBlur && GraphicsInfo.api === GraphicsInfo.Software
    readonly property bool shaderBlur: hasBlur && !softwareBlur
    clip: true
    Accessible.ignored: true
    function softwareSource() {
        // 转成 ASCII 再编码，提供者解一层百分号转义即可取回原始文件 URL。
        const bytes = encodeURIComponent(source.toString());
        const key = Qt.btoa(bytes).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
        return "image://wallpaperblur/" + Math.round(blurPercent) + "/" + key;
    }

    Image {
        id: picture
        anchors.fill: parent
        asynchronous: true
        source: backdrop.softwareBlur ? backdrop.softwareSource() : backdrop.source
        fillMode: Image.PreserveAspectCrop
        sourceSize: Qt.size(Math.max(1, Math.ceil(width * Screen.devicePixelRatio)),
                            Math.max(1, Math.ceil(height * Screen.devicePixelRatio)))
        visible: backdrop.ready && !backdrop.shaderBlur
        opacity: backdrop.shaderBlur ? 1 : Math.max(0, Math.min(1, backdrop.imageOpacity))
    }
    // MultiEffect 直接采样隐藏的原图，透明度只作用在最终合成上。
    Loader {
        anchors.fill: parent
        active: backdrop.shaderBlur && backdrop.ready
        sourceComponent: MultiEffect {
            source: picture
            opacity: Math.max(0, Math.min(1, backdrop.imageOpacity))
            blurEnabled: true
            blurMax: 48
            blur: Math.max(0, Math.min(1, backdrop.blurPercent / 100))
            autoPaddingEnabled: false
        }
    }
}
