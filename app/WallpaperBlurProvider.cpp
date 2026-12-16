#include "WallpaperBlurProvider.h"
#include <QImageReader>
#include <QUrl>
#include <cmath>

namespace {
// 两次一维卷积得到二维高斯模糊，边缘沿用最邻近的像素。预乘颜色可保留透明 PNG 的边缘。
QImage blurPass(const QImage &input, const QList<double> &kernel, bool horizontal) {
    QImage result(input.size(), QImage::Format_ARGB32_Premultiplied);
    if (result.isNull())
        return { };
    const int radius = int(kernel.size()) / 2;
    for (int y = 0; y < input.height(); ++y) {
        auto *out = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < input.width(); ++x) {
            double r = 0, g = 0, b = 0, a = 0;
            for (int offset = -radius; offset <= radius; ++offset) {
                const int sy = horizontal ? y : qBound(0, y + offset, input.height() - 1);
                const int sx = horizontal ? qBound(0, x + offset, input.width() - 1) : x;
                const QRgb pixel = reinterpret_cast<const QRgb *>(input.constScanLine(sy))[sx];
                const auto weight = kernel.at(offset + radius);
                r += weight * qRed(pixel);
                g += weight * qGreen(pixel);
                b += weight * qBlue(pixel);
                a += weight * qAlpha(pixel);
            }
            out[x] = qRgba(qRound(r), qRound(g), qRound(b), qRound(a));
        }
    }
    return result;
}
}

WallpaperBlurProvider::WallpaperBlurProvider()
    : QQuickImageProvider(QQuickImageProvider::Image, QQmlImageProviderBase::ForceAsynchronousImageLoading) {
}

QImage WallpaperBlurProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize) {
    const auto slash = id.indexOf('/');
    const int percent = id.left(slash).toInt();
    const auto ascii = QByteArray::fromBase64(id.mid(slash + 1).toLatin1(), QByteArray::Base64UrlEncoding);
    const auto url = QUrl::fromEncoded(QByteArray::fromPercentEncoding(ascii));
    if (slash < 1 || percent < 1 || percent > 100 || !url.isLocalFile() || requestedSize.isEmpty())
        return { };
    QImageReader reader(url.toLocalFile());
    const auto original = reader.size();
    if (original.isEmpty())
        return { };
    // 先截取视口所需的中心区域；长图和全景图在小窗口中只需为可见部分分配卷积缓冲。
    const QSize crop = requestedSize.scaled(original, Qt::KeepAspectRatio);
    if (crop.isEmpty())
        return { };
    reader.setClipRect(QRect((original.width() - crop.width()) / 2, (original.height() - crop.height()) / 2,
        crop.width(), crop.height()));
    const double sigma = percent * 0.16;
    const int reduction = qMax(1, int(sigma / 2.0));
    const QSize work(qMax(1, requestedSize.width() / reduction), qMax(1, requestedSize.height() / reduction));
    reader.setScaledSize(work);
    const QImage input = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (input.isNull())
        return { };
    const double scaledSigma = sigma / reduction;
    const int radius = qCeil(3 * scaledSigma);
    QList<double> kernel(2 * radius + 1);
    double sum = 0;
    for (int i = -radius; i <= radius; ++i) {
        kernel[i + radius] = std::exp(-double(i * i) / (2 * scaledSigma * scaledSigma));
        sum += kernel[i + radius];
    }
    for (auto &value : kernel)
        value /= sum;
    const auto result = blurPass(blurPass(input, kernel, true), kernel, false);
    if (size)
        *size = result.size();
    return result;
}
