// Glyph.qml · 用 Canvas 绘制侧栏、工具栏和操作按钮的线条图标。
// 调用者通过 symbol 选择形状，通过 ink 指定颜色。
import QtQuick

// 线条图标统一用 24 × 24 坐标绘制，跟随控件颜色和屏幕缩放。
Canvas {
    id: icon
    property string symbol: ""
    property color ink: palette.windowText
    implicitWidth: 20
    implicitHeight: 20
    // 按钮状态变化后可能只改变图标颜色，显式请求重绘可把变化反映到画布。
    onSymbolChanged: requestPaint()
    onInkChanged: requestPaint()
    onPaint: {
        // 先清理上次绘制的状态，再把 24 × 24 的设计坐标缩放到当前尺寸。
        const g = getContext("2d");
        g.reset();
        g.scale(width / 24, height / 24);
        g.strokeStyle = ink;
        g.lineWidth = 1.75;
        g.lineCap = "round";
        g.lineJoin = "round";
        // points 按 x、y 成对给出顶点，从第一点起笔依次连线。闭合轮廓在末尾再给一次起点。
        function line(points) {
            g.beginPath();
            g.moveTo(points[0], points[1]);
            for (let i = 2; i < points.length; i += 2)
                g.lineTo(points[i], points[i + 1]);
            g.stroke();
        }
        // 圆形使用同一套描边设置，用于人物头像、设置滑块和网络节点等细节。
        function circle(x, y, r) {
            g.beginPath();
            g.arc(x, y, r, 0, Math.PI * 2);
            g.stroke();
        }
        function roundedBox(x, y, w, h, r) {
            g.beginPath();
            g.roundedRect(x, y, w, h, r, r);
            g.stroke();
        }
        // 每个分支绘制一种图标。例如 transfer 用两条反向折线表示互传，network 把三个圆连成网络。
        switch (symbol) {
        case "transfer":
            line([3, 8, 19, 8, 14, 3]);
            line([21, 16, 5, 16, 10, 21]);
            break;
        case "sidebar":
            roundedBox(2.5, 4, 19, 16, 3);
            line([9, 4, 9, 20]);
            break;
        case "theme":
            g.beginPath();
            g.moveTo(5, 15);
            g.bezierCurveTo(-1, 8, 6, 2, 13, 3.5);
            g.bezierCurveTo(20, 4, 24, 13, 18, 15);
            g.bezierCurveTo(14, 16, 13, 12, 11, 14.5);
            g.bezierCurveTo(9, 17, 14, 18, 11, 20);
            g.bezierCurveTo(8, 21, 5.5, 18, 5, 15);
            g.stroke();
            circle(7, 9, 0.65);
            circle(11, 6.8, 0.65);
            circle(16, 8.5, 0.65);
            break;
        case "info":
            circle(12, 12, 9);
            line([12, 11, 12, 16.5]);
            g.beginPath();
            g.fillStyle = ink;
            g.arc(12, 7.5, 1.1, 0, Math.PI * 2);
            g.fill();
            break;
        case "chat":
            line([4, 5, 20, 5, 20, 16, 10, 16, 5, 20, 5, 16, 4, 16, 4, 5]);
            break;
        case "device":
            roundedBox(3, 4, 18, 12, 2.5);
            line([12, 16, 12, 20]);
            line([8, 20, 16, 20]);
            break;
        case "windows":
            g.fillStyle = ink;
            g.fillRect(2.5, 2.5, 8.7, 8.7);
            g.fillRect(12.8, 2.5, 8.7, 8.7);
            g.fillRect(2.5, 12.8, 8.7, 8.7);
            g.fillRect(12.8, 12.8, 8.7, 8.7);
            break;
        case "android":
            // 天线连着半圆头部；眼睛留空，明暗主题都透出节点底色。
            line([5.4, 4.5, 8.2, 8.8]);
            line([18.6, 4.5, 15.8, 8.8]);
            g.fillStyle = ink;
            g.beginPath();
            g.arc(12, 17.5, 10.5, Math.PI, 2 * Math.PI);
            g.closePath();
            g.fill();
            g.globalCompositeOperation = "destination-out";
            for (const x of [7.4, 16.6]) {
                g.beginPath();
                g.arc(x, 13.3, 1.15, 0, 2 * Math.PI);
                g.fill();
            }
            break;
        case "linux":
            // 企鹅的头、垂下的双翼和分开的脚组成外轮廓，腹部和脸部用留白刻画。
            g.fillStyle = ink;
            g.beginPath();
            g.moveTo(7.1, 7.1);
            g.bezierCurveTo(6.8, .1, 17.1, .2, 16.8, 7.1);
            g.bezierCurveTo(16.6, 9.9, 20.5, 12.1, 20.9, 16.2);
            g.quadraticCurveTo(21.2, 18.5, 18.4, 17.3);
            g.quadraticCurveTo(18, 19, 17.3, 19.6);
            g.quadraticCurveTo(21.3, 20.7, 19.5, 22.1);
            g.quadraticCurveTo(16.4, 23.3, 14.2, 21.6);
            g.quadraticCurveTo(12, 22.5, 9.8, 21.6);
            g.quadraticCurveTo(7.6, 23.3, 4.5, 22.1);
            g.quadraticCurveTo(2.7, 20.7, 6.7, 19.6);
            g.quadraticCurveTo(6, 19, 5.6, 17.3);
            g.quadraticCurveTo(2.8, 18.5, 3.1, 16.2);
            g.bezierCurveTo(3.5, 12.1, 7.4, 9.9, 7.1, 7.1);
            g.fill();
            g.globalCompositeOperation = "destination-out";
            g.beginPath();
            g.ellipse(7.8, 10.2, 8.4, 9.4);
            g.fill();
            for (const x of [9.1, 12.6]) {
                g.beginPath();
                g.ellipse(x, 5, 2.3, 3);
                g.fill();
            }
            g.beginPath();
            g.moveTo(9.5, 8.3);
            g.lineTo(14.5, 8.3);
            g.lineTo(12, 10);
            g.fill();
            break;
        case "group":
            circle(9, 8, 3.25);
            g.beginPath();
            g.moveTo(2, 19);
            g.bezierCurveTo(2, 12.6, 16, 12.6, 16, 19);
            g.stroke();
            g.beginPath();
            g.arc(15, 8, 3, -1.15, 1.15);
            g.stroke();
            g.beginPath();
            g.moveTo(17, 14);
            g.quadraticCurveTo(20.5, 15, 21, 19);
            g.stroke();
            break;
        case "filter":
            line([3, 5, 21, 5, 14, 13, 14, 19, 10, 21, 10, 13, 3, 5]);
            break;
        case "settings":
            line([4, 7, 10, 7]);
            line([15, 7, 20, 7]);
            circle(12.5, 7, 2.5);
            line([4, 17, 7, 17]);
            line([12, 17, 20, 17]);
            circle(9.5, 17, 2.5);
            break;
        case "plus":
            line([12, 5, 12, 19]);
            line([5, 12, 19, 12]);
            break;
        case "file":
            line([6, 3, 14, 3, 19, 8, 19, 21, 6, 21, 6, 3]);
            line([13, 3, 13, 9, 19, 9]);
            break;
        case "image":
            line([3, 4, 21, 4, 21, 20, 3, 20, 3, 4]);
            circle(8, 9, 1.5);
            line([4, 18, 9, 13, 12, 16, 16, 11, 21, 16]);
            break;
        case "send":
            line([3, 10, 21, 3, 15, 21, 11, 13, 3, 10]);
            line([11, 13, 21, 3]);
            break;
        case "back":
            line([11, 5, 4, 12, 11, 19]);
            line([5, 12, 21, 12]);
            break;
        case "network":
            circle(12, 5, 2.5);
            circle(5, 18, 2.5);
            circle(19, 18, 2.5);
            line([11, 8, 6, 15]);
            line([13, 8, 18, 15]);
            line([8, 18, 16, 18]);
            break;
        case "link":
            g.beginPath();
            g.moveTo(9.5, 8.5);
            g.lineTo(13.2, 4.8);
            g.bezierCurveTo(17.8, .2, 24, 6.5, 19.4, 11.1);
            g.lineTo(15.7, 14.8);
            g.moveTo(14.5, 15.5);
            g.lineTo(10.8, 19.2);
            g.bezierCurveTo(6.2, 23.8, 0, 17.5, 4.6, 12.9);
            g.lineTo(8.3, 9.2);
            g.stroke();
            line([8.7, 15.3, 15.3, 8.7]);
            break;
        case "copy":
            roundedBox(8, 8, 12.5, 13, 2.5);
            g.beginPath();
            g.moveTo(15.5, 5);
            g.quadraticCurveTo(15, 3, 13, 3);
            g.lineTo(6, 3);
            g.quadraticCurveTo(3.5, 3, 3.5, 5.5);
            g.lineTo(3.5, 13.5);
            g.quadraticCurveTo(3.5, 16, 5.5, 16);
            g.stroke();
            break;
        case "chevronDown":
            line([5, 9, 12, 16, 19, 9]);
            break;
        case "check":
            line([4, 12, 9, 17, 20, 6]);
            break;
        case "close":
            line([6, 6, 18, 18]);
            line([18, 6, 6, 18]);
            break;
        case "folder":
            line([3, 6, 9, 6, 12, 9, 21, 9, 21, 19, 3, 19, 3, 6]);
            break;
        }
    }
}
