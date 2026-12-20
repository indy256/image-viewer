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
#include <QTransform>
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

// Transposing the DCT can change integer IDCT rounding by a few levels.
static bool samePhoto(const QImage &a, const QImage &b)
{
    if (a.isNull() || a.size() != b.size())
        return false;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            if (qAbs(qRed(p) - qRed(q)) > 4 || qAbs(qGreen(p) - qGreen(q)) > 4
                || qAbs(qBlue(p) - qBlue(q)) > 4)
                return false;
        }
    }
    return true;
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
    const auto save = [&](const SaveSource &source, const SaveOptions &options, bool *usedExif = nullptr) {
        const QString error = saveImage(source, options, usedExif);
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
    // An unrelated APP1 (such as XMP) can precede the EXIF segment.
    const auto otherApp1 = QByteArray::fromHex("ffe10005584d50");
    const QString mixed = directory.filePath("mixed.jpg");
    writeFixture(mixed, QByteArray(original).insert(2, otherApp1));
    check(openJpeg(mixed).image == rotated.image, "locate EXIF after another APP1");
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

    auto left = source;
    left.quarterTurns = -1;
    save(left, {png});
    const QImage turned(png);
    check(turned.convertToFormat(image.format()) == image.transformed(QTransform().rotate(-90))
              && turned.colorSpace() == image.colorSpace(), "rotated 16-bit PNG, alpha and profile");
    save(left, {jpg});
    check(openJpeg(jpg).image.size() == image.size().transposed(), "rotated Jpegli dimensions");

    const QString photo = directory.filePath("turn.jpg");
    const QString output = directory.filePath("turned.jpg");
    bool usedExif = false;
    const auto turn = [&](const QByteArray &data, int turns) {
        writeFixture(photo, data);
        auto src = openJpeg(photo);
        src.quarterTurns = turns;
        save(src, {output, 90, true}, &usedExif);
        const auto result = openJpeg(output);
        const auto expected = src.image.transformed(QTransform().rotate(90 * turns));
        check(usedExif ? result.image == expected : samePhoto(result.image, expected),
              "saved JPEG matches displayed rotation");
        check(result.image.colorSpace() == src.image.colorSpace(), "rotation retains ICC profile");
        return readFile(output);
    };
    // EXIF rotation should produce the same bytes as ordinary optimization
    // followed by changing the orientation, including when a turn cancels it.
    auto expected = bytes;
    const auto markerOffset = expected.indexOf(exif);
    if (markerOffset < 0)
        return 1;
    expected[markerOffset + 28] = 3;
    check(turn(original, 1) == expected && usedExif, "optimize before EXIF rotation");
    check(turn(bytes, 1) == expected && usedExif, "keep optimized scan data on a tie");
    expected[markerOffset + 28] = 1;
    check(turn(original, -1) == expected && usedExif, "optimize when the turn cancels EXIF");

    // Treat an unset orientation (0) like normal (1). Transpose works even
    // with incomplete blocks. A turn that cancels orientation needs no transform.
    for (const QSize size : {QSize(64, 48), QSize(63, 45)}) {
        check(detail.copy(QRect(QPoint(), size)).save(photo, "JPEG", 95), "rotation fixture");
        const auto raw = readFile(photo);
        for (int i = 0; i <= 8; ++i) {
            auto marker = exif;
            marker[28] = char(i);
            const auto saved = turn(QByteArray(raw).insert(2, marker), 1);
            const bool fallback = i == 8 || (size.width() == 63 && i != 4);
            check(usedExif == fallback, "lossless transform or EXIF as appropriate");
            if (fallback) {
                constexpr int expected[] = {6, 6, 7, 8, 5, 2, 3, 4, 1};
                marker[28] = char(expected[i]);
                check(saved.contains(marker) && saved.size() <= raw.size() + marker.size(),
                      "EXIF rotation preserves the tag and does not inflate the JPEG");
            } else {
                marker[28] = 1;
                check(saved.contains(marker), "physical rotation clears EXIF orientation");
            }
        }
        if (size.width() == 64) {
            auto data = raw;
            for (int i = 0; i < 4; ++i) {
                data = turn(data, 1);
                check(!usedExif, "four physical rotations");
            }
            writeFixture(photo, raw);
            check(openJpeg(output).image == openJpeg(photo).image, "four turns restore exact pixels");
        } else {
            const auto smaller = turn(raw, 0);
            const auto tagged = turn(raw, -1);
            check(usedExif && QByteArray(tagged).remove(2, 36) == smaller,
                  "add EXIF to the smallest lossless JPEG");
            auto upright = tagged;
            upright[2 + 29] = 1;
            check(turn(tagged, 1) == upright && usedExif, "update big-endian EXIF in place");
            auto unset = tagged;
            unset[2 + 29] = 0;
            check(turn(unset, -1) == tagged && usedExif, "replace zero big-endian orientation");
            const auto description = QByteArray::fromHex(
                "ffe100274578696600004d4d002a000000080001010e0002000000050000001a000000007465737400");
            const auto extended = turn(QByteArray(raw).insert(2, description), 2);
            check(usedExif && extended.contains(description.mid(18)) && extended.endsWith(smaller.mid(2)),
                  "preserve existing EXIF data when adding an orientation");
        }
    }

    // For 4:2:0, a clockwise turn requires complete rows of 16 pixels.
    // Counterclockwise needs complete columns instead.
    for (const QSize size : {QSize(63, 48), QSize(64, 45)}) {
        save({detail.copy(QRect(QPoint(), size)), png, {}}, {photo, 90});
        const auto raw = readFile(photo);
        turn(raw, 1);
        check(usedExif == (size.height() == 45), "clockwise partial blocks");
        turn(raw, 3);
        check(usedExif == (size.width() == 63), "counterclockwise partial blocks");
        turn(raw, 2);
        check(usedExif, "half turn requires both dimensions aligned");
    }

    auto tagged = original;
    tagged[2 + 28] = 3;
    check(turn(original + "video", 1) == tagged + "video" && usedExif, "preserve appended data");
    check(turn(original + original, 1) == tagged + original && usedExif,
          "preserve a second JPEG after the first end marker");
    const auto mpf = QByteArray::fromHex("ffe200064d504600");
    const auto jfifThumbnail = QByteArray::fromHex("ffe000164a46494600010100000100010201010203040506");
    const auto adobeExtra = QByteArray::fromHex("ffee001241646f62650064000000000174657374");
    for (const auto &marker : {mpf, jfifThumbnail, adobeExtra}) {
        const auto protectedJpeg = QByteArray(original).insert(2, marker);
        check(turn(protectedJpeg, 1) == QByteArray(tagged).insert(2, marker) && usedExif,
              "preserve MPF offsets, JFIF thumbnails and extended Adobe markers");
        check(turn(protectedJpeg, 0) == protectedJpeg, "skip unsafe metadata rewrite");
    }
    const auto warning = QByteArray(64, 'x');
    check(turn(QByteArray(original).insert(2, warning), 1) == QByteArray(tagged).insert(2, warning)
              && usedExif, "preserve original scan data on JPEG warnings");
    const auto raw = QByteArray(original).remove(2, exif.size());
    const auto comment = QByteArray::fromHex("fffe00064d504600");
    // A comment before EXIF lets the optimizer move the JFIF marker to the front.
    const auto withComment = QByteArray(original).insert(2, comment);
    const auto reordered = turn(withComment, 1);
    check(usedExif && reordered.size() < withComment.size() && reordered.contains(comment)
              && reordered.contains(tagged.mid(2, exif.size())), "locate EXIF after marker reordering");
    // The thumbnail has its own orientation. Adding the primary tag must
    // leave the linked directory and its offset intact.
    const auto thumbnail = QByteArray::fromHex(
        "ffe1002845786966000049492a000800000000000e000000010012010300010000000600000000000000");
    writeFixture(photo, QByteArray(raw).insert(2, thumbnail));
    auto inPlace = openJpeg(photo);
    check(inPlace.image.size() == detail.size(), "ignore thumbnail orientation");
    inPlace.quarterTurns = 1;
    save(inPlace, {photo, 90, true}, &usedExif);
    check(usedExif && readFile(photo).contains(thumbnail.mid(18))
              && openJpeg(photo).image == inPlace.rotatedImage(), "rotate in place with thumbnail");

    const auto beforeFailure = readFile(output);
    const auto full = QByteArray::fromHex("ffe1ffff4578696600004d4d002a00000008")
                          .leftJustified(65537, '\0');
    auto outOfRange = exif;
    outOfRange[28] = 9;
    for (const auto &header : {mpf, exif + exif, exif.left(10) + QByteArray(26, 'x'), full, outOfRange}) {
        writeFixture(photo, QByteArray(raw).insert(2, header));
        auto unsafe = openJpeg(photo);
        unsafe.quarterTurns = 1;
        check(!unsafe.image.isNull() && !saveImage(unsafe, {output, 90, true}).isEmpty()
                  && readFile(output) == beforeFailure, "reject unsafe orientation edits atomically");
    }

    for (const auto &data : {original + "video", QByteArray(original).insert(2, warning)})
        check(turn(data, 0) == data && !usedExif, "preserve appended data and warning JPEGs");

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
