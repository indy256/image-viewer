// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "imageio.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QTemporaryDir>
#include <turbojpeg.h>

#include <cstdio>
#include <memory>

static QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static SaveSource openJpeg(const QString &path)
{
    QString error;
    return {loadJpeg(path, error), path, fileStamp(QFileInfo(path))};
}

static int subsampling(const QString &path)
{
    const auto data = readFile(path);
    std::unique_ptr<void, decltype(&tj3Destroy)> decoder(tj3Init(TJINIT_DECOMPRESS), tj3Destroy);
    const auto *bytes = reinterpret_cast<const unsigned char *>(data.constData());
    if (!decoder || tj3DecompressHeader(decoder.get(), bytes, size_t(data.size())) < 0)
        return -1;
    return tj3Get(decoder.get(), TJPARAM_SUBSAMP);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid())
        return 1;
    QImageReader::setAllocationLimit(1024);
    int failures = 0;
    const auto check = [&](bool ok, const char *label) {
        if (!ok) {
            std::fprintf(stderr, "Failed: %s\n", label);
            ++failures;
        }
    };
    const auto writeFixture = [&](const QString &path, const QByteArray &data) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush(),
              "write JPEG fixture");
    };
    const auto save = [&](const SaveSource &source, const SaveOptions &options) {
        const QString error = saveImage(source, options);
        if (!error.isEmpty()) {
            std::fprintf(stderr, "Saving %s: %s\n", qPrintable(options.path), qPrintable(error));
            ++failures;
        }
    };

    QImage image(257, 129, QImage::Format_RGBA64);
    image.setColorSpace(QColorSpace::SRgb);
    image.fill(Qt::transparent);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 64; x < image.width(); ++x) {
            image.setPixelColor(x, y, x < 128 ? QColor(255, 0, 0, 128)
                : QColor::fromRgba64(x * 191, y * 433, (x + y) * 161, 65535));
        }
    }
    const SaveSource source{image, directory.filePath("source.webp"), {}};
    const QString png = directory.filePath(QStringLiteral("test \u2603.PnG"));
    save(source, {png});
    const QImage decoded(png);
    check(decoded.convertToFormat(QImage::Format_RGBA64) == image, "16-bit PNG pixels and alpha");
    check(decoded.colorSpace() == image.colorSpace(), "PNG color profile");
    const QString jpg = directory.filePath("test.JpEg");
    save(source, {jpg});
    const auto jpeg = openJpeg(jpg);
    check(jpeg.image.size() == image.size(), "Jpegli output dimensions");
    check(jpeg.image.colorSpace() == image.colorSpace(), "JPEG color profile");
    if (!jpeg.image.isNull()) {
        const QColor white = jpeg.image.pixelColor(32, 24);
        const QColor pink = jpeg.image.pixelColor(96, 24);
        check(white.red() > 249 && white.green() > 249 && white.blue() > 249, "white background");
        check(pink.red() > 245 && qAbs(pink.green() - 127) < 8 && qAbs(pink.blue() - 127) < 8,
              "partial alpha composited on white");
    }

    // Odd dimensions and a large, detailed image exercise multiple output buffers.
    QImage detail(511, 383, QImage::Format_RGB32);
    for (int y = 0; y < detail.height(); ++y)
        for (int x = 0; x < detail.width(); ++x)
            detail.setPixel(x, y, qRgb(x * 19 + y, x + y * 7, x * y));
    const SaveSource textured{detail, png, {}};
    const QString low = directory.filePath("low.jpg");
    const QString high = directory.filePath("high.JPG");
    save(textured, {low, 1});
    save(textured, {high, 100});
    check(openJpeg(low).image.size() == detail.size() && openJpeg(high).image.size() == detail.size(),
          "JPEG quality endpoints decode");
    check(QFileInfo(low).size() < QFileInfo(high).size() && QFileInfo(high).size() > 16384,
          "JPEG quality controls file size");
    check(subsampling(jpg) == TJSAMP_420 && subsampling(high) == TJSAMP_444,
          "full chroma resolution at high quality");

    // Make an unoptimized JPEG with EXIF orientation 6 (90 degrees clockwise).
    QByteArray original;
    QBuffer buffer(&original);
    detail.setColorSpace(QColorSpace::DisplayP3);
    if (!buffer.open(QIODevice::WriteOnly) || !detail.save(&buffer, "JPEG", 95))
        return 1;
    buffer.close();
    const QByteArray exif = QByteArray::fromHex(
        "ffe1002245786966000049492a0008000000010012010300010000000600000000000000");
    original.insert(2, exif);
    const QString input = directory.filePath("photo.jpg");
    writeFixture(input, original);
    const auto rotated = openJpeg(input);
    check(rotated.image.size() == detail.size().transposed(), "oriented source");
    const QString optimized = directory.filePath("optimized.jpg");
    save(rotated, {optimized, 90, true});
    const auto result = openJpeg(optimized);
    const QByteArray bytes = readFile(optimized);
    check(!bytes.isEmpty() && bytes.size() < original.size(), "lossless size reduction");
    check(result.image == rotated.image && bytes.contains(exif), "preserved pixels and orientation");
    check(result.image.colorSpace() == detail.colorSpace(), "preserved ICC profile");
    check(readFile(input) == original, "original file untouched");
    save(result, {optimized, 90, true});
    check(readFile(optimized) == bytes, "repeat optimization keeps original bytes");
    save(rotated, {jpg});
    check(openJpeg(jpg).image.size() == rotated.image.size(), "re-encoded orientation applied once");
    save(rotated, {png});
    check(QImage(png).convertToFormat(QImage::Format_RGB32) == rotated.image, "oriented PNG");

    const auto checkCopy = [&](const QByteArray &data, const char *label) {
        const QString photo = directory.filePath("extra.jpg");
        const QString copy = directory.filePath("copy.jpg");
        writeFixture(photo, data);
        save(openJpeg(photo), {copy, 90, true});
        check(readFile(copy) == data, label);
    };
    checkCopy(original + "video", "preserved data appended to the JPEG");
    checkCopy(QByteArray(original).insert(2, QByteArray::fromHex("ffe200064d504600")),
              "preserved multi-picture file");
    checkCopy(QByteArray(original).insert(2, QByteArray(64, 'x')), "preserved JPEG with warnings");

    check(!saveImage({}, {jpg}).isEmpty(), "no image");
    check(!saveImage(source, {directory.filePath("test.gif")}).isEmpty(), "unsupported format");
    check(!saveImage(source, {source.path}).isEmpty() && !QFileInfo::exists(source.path),
          "WebP input support does not enable WebP output");
    check(!saveImage(source, {directory.filePath("missing/test.png")}).isEmpty(), "unwritable path");
    check(!saveImage(source, {optimized, 0}).isEmpty(), "invalid quality");
    check(!saveImage(source, {optimized, 90, true}).isEmpty(), "cannot optimize a non-JPEG");
    const SaveSource tooWide{QImage(65536, 1, QImage::Format_RGB888), png, {}};
    check(!saveImage(tooWide, {optimized}).isEmpty(), "Jpegli reports a dimension error");
    writeFixture(input, "changed");
    check(!saveImage(rotated, {optimized, 90, true}).isEmpty(), "changed JPEG source");
    check(readFile(optimized) == bytes, "failed saves leave destination intact");
    const SaveOptions newTarget{directory.filePath("appeared.png")};
    save(textured, {newTarget.path});
    check(!saveImage(source, newTarget).isEmpty(), "new destination requires confirmation");
    const SaveOptions replacedTarget{newTarget.path};
    save(source, {newTarget.path});
    check(!saveImage(textured, replacedTarget).isEmpty(), "changed destination requires confirmation");
    check(QImage(newTarget.path).convertToFormat(image.format()) == image, "preserved later changes");

    // Use the samples in the pinned codec archives and the viewer's plugins.
    for (const QString &path : app.arguments().mid(1)) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QImage decoded = reader.read();
        if (decoded.isNull()) {
            std::fprintf(stderr, "Reading %s: %s\n", qPrintable(path), qPrintable(reader.errorString()));
            ++failures;
            continue;
        }
        const SaveSource sample{decoded, path, {}};
        save(sample, {png});
        save(sample, {jpg});
        check(QImage(png).convertToFormat(QImage::Format_ARGB32)
                  == decoded.convertToFormat(QImage::Format_ARGB32), "PNG conversion pixels");
        check(openJpeg(jpg).image.size() == decoded.size(), "JPEG conversion dimensions");
    }
    std::printf("Image saving tests: %d failures\n", failures);
    return failures ? 1 : 0;
}
