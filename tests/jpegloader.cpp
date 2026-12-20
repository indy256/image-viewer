// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only
#include "imageio.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QTemporaryDir>
#include <QtEndian>

#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QImageReader::setAllocationLimit(1024);
    QTemporaryDir directory;
    if (!directory.isValid())
        return 1;

    // Generate a synthetic fixture so the test needs no external image files.
    QImage source(32, 32, QImage::Format_RGB888);
    for (int y = 0; y < source.height(); ++y)
        for (int x = 0; x < source.width(); ++x)
            source.setPixelColor(x, y, QColor(x * 7, y * 7, (x + y) * 3));
    QByteArray clean;
    QBuffer buffer(&clean);
    if (!buffer.open(QIODevice::WriteOnly) || !source.save(&buffer, "JPEG", 90))
        return 1;
    buffer.close();

    int failures = 0;
    auto path = [&](const char *name) { return directory.filePath(QString::fromLatin1(name) + ".jpg"); };
    auto check = [&](const char *name, int index, int count) {
        const auto result = loadImageFile(path(name), index);
        const bool success = count > 0;
        if (result.index != index || result.imageCount != count || bool(result) != success
            || result.error.isEmpty() != success) {
            std::fprintf(stderr, "%s[%d]: decoded %d image(s): %s\n", name, index,
                         result.imageCount, qPrintable(result.error));
            ++failures;
        }
        return result.image;
    };
    auto decode = [&](const char *name, const QByteArray &data, int count = 1) {
        QFile file(path(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
            ++failures;
            return QImage();
        }
        file.close();
        return check(name, 0, count);
    };

    const QImage reference = decode("clean", clean);
    // A second photo can have a JPEG thumbnail of its own. Count the two
    // top-level images, even if there are more SOI markers in their metadata.
    auto thumbnail = QByteArray::fromHex("ffe000004a4658580010") + clean;
    qToBigEndian<quint16>(quint16(thumbnail.size() - 2), thumbnail.data() + 2);
    const auto preview = QByteArray(clean).insert(2, thumbnail);
    decode("thumbnail-only", preview);
    decode("scan-with-original", clean + preview, 2);
    decode("padded", clean + QByteArray(4, '\0') + clean, 2);
    decode("three-images", preview + clean + preview, 3);
    decode("mpf", QByteArray(clean).insert(2, QByteArray::fromHex("ffe200064d504600")) + clean, 2);
    decode("truncated-second", clean + clean.chopped(2));
    decode("missing-frame", clean + QByteArray::fromHex("ffd8ffda0002ffd9"));
    decode("video", clean + "video" + clean);

    // Every selectable image has distinct dimensions. Marker data inside the
    // first image and padding between streams must not shift the numbering.
    QByteArray sequence = preview;
    for (int i = 1; i < 9; ++i) {
        QByteArray frame;
        QBuffer output(&frame);
        if (!output.open(QIODevice::WriteOnly) || !source.copy(0, 0, 32 - i, 32).save(&output, "JPEG"))
            return 1;
        sequence += QByteArray(3, '\0') + frame;
    }
    const auto first = decode("sequence", sequence, 9);
    for (int i = 0; i < 9; ++i) {
        const auto image = i == 0 ? first : check("sequence", i, 9);
        if (image.size() != QSize(32 - i, 32)) {
            std::fprintf(stderr, "Could not select JPEG %d of 9\n", i + 1);
            ++failures;
        }
    }
    check("sequence", 9, 0);
    check("sequence", -1, 0);
    check("truncated-second", 1, 0);
    check("thumbnail-only", 1, 0);

    QByteArray headerWarning = clean;
    headerWarning.insert(2, QByteArray(379, 'x'));
    QByteArray scanWarning = clean;
    scanWarning.insert(scanWarning.size() - 2, QByteArray(379, 'x'));
    for (const QImage &image : {decode("header-warning", headerWarning),
                               decode("scan-warning", scanWarning)}) {
        if (image != reference) {
            std::fprintf(stderr, "Recovered pixels differ from clean JPEG\n");
            ++failures;
        }
    }
    decode("invalid", "not a JPEG", 0);
    decode("truncated-header", clean.left(20), 0);
    // Valid header followed by an invalid marker must remain a fatal error.
    const qsizetype scan = clean.indexOf(QByteArray::fromHex("ffda"));
    if (scan < 0) {
        ++failures;
    } else {
        QByteArray fatal = clean;
        fatal[scan + 1] = char(0x02);
        decode("fatal-marker", fatal, 0);
    }
    std::printf("JPEG regression tests: %d failures\n", failures);
    return failures ? 1 : 0;
}
