// 软件渲染没有片元着色器，壁纸预览与会话背景通过同一个异步图片提供者计算高斯模糊。
#pragma once
#include <QQuickImageProvider>

class WallpaperBlurProvider final : public QQuickImageProvider {
public:
    WallpaperBlurProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
