// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QDateTime>
#include <QFileInfo>
#include <QImage>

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

QImage loadJpeg(const QString &path, QString &error);

struct SaveSource {
    QImage image;
    QString path;
    FileStamp stamp;

    bool isJpeg() const { return imageFormat(QFileInfo(path)) == "jpeg"; }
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

// Returns an empty string after a successful commit, otherwise an error.
QString saveImage(const SaveSource &source, const SaveOptions &options);
