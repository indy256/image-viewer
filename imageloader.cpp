// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "imageio.h"

#include <QImageReader>

LoadedImage loadImageFile(const QString &path, int imageIndex)
{
    const auto format = imageFormat(QFileInfo(path));
    if (format == "jpeg")
        return loadJpeg(path, imageIndex);
    if (imageIndex < 0)
        return {imageIndex, QStringLiteral("Invalid image index.")};

    QImageReader reader(path, format);
    reader.setAutoTransform(true);
    if (imageIndex && !reader.jumpToImage(imageIndex)) {
        // WebP frames can contain only the changes since the preceding frame.
        // Let Qt composite them in order, stopping at the requested frame.
        if (!reader.supportsAnimation() || imageIndex >= reader.imageCount())
            return {imageIndex, QStringLiteral("The requested image is missing.")};
        for (int i = 0; i < imageIndex; ++i) {
            if (reader.read().isNull())
                return {imageIndex, reader.errorString()};
        }
    }
    const auto image = reader.read();
    if (image.isNull())
        return {imageIndex, reader.errorString()};
    return {imageIndex, {}, image, reader.imageCount()};
}
