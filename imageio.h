// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QDateTime>
#include <QFileInfo>
#include <QImage>
#include <QIODevice>

using FileStamp = QPair<qint64, QDateTime>;

inline FileStamp fileStamp(const QFileInfo &file)
{
    return {file.size(), file.lastModified()};
}

inline QByteArray imageFormat(const QFileInfo &file)
{
    const QByteArray suffix = file.suffix().toLower().toLatin1();
    if (suffix == "jpg")
        return "jpeg";
    if (suffix == "png" || suffix == "jpeg" || suffix == "jp2" || suffix == "webp"
        || suffix == "heic" || suffix == "heif" || suffix == "avif")
        return suffix;
    return {};
}

struct LoadedImage {
    int index = 0; // Zero selects the primary image. Keep the index on failure too.
    QString error;
    QImage image;
    int imageCount = 0;

    explicit operator bool() const { return !image.isNull(); }
};

LoadedImage loadImageFile(const QString &path, int imageIndex = 0);
LoadedImage loadJpeg(const QString &path, int imageIndex);

struct SaveSource {
    QImage image;
    QString path;
    FileStamp stamp;
    int quarterTurns = 0; // Clockwise, after the source's EXIF orientation.
    int imageIndex = 0;

    bool isJpeg() const { return imageFormat(QFileInfo(path)) == "jpeg"; }
    QImage rotatedImage() const;
};

struct SaveOptions {
    QString path;
    int quality = 90;
    bool optimizeJpeg = false;
    // Snapshot the destination before showing JPEG settings or starting work.
    FileStamp destinationStamp = fileStamp(QFileInfo(path));

    QByteArray format() const
    {
        const auto format = imageFormat(QFileInfo(path));
        return format == "jpeg" || format == "png" ? format : QByteArray();
    }
};

QString writeLosslessJpeg(QIODevice &file, const SaveSource &source, bool &usedExifOrientation);

// Returns an empty string after a successful commit, otherwise an error.
QString saveImage(const SaveSource &source, const SaveOptions &options,
                  bool *usedExifOrientation = nullptr);
