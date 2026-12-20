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
#include <QtEndian>
#include <turbojpeg.h>

#include <cstdio>
#include <memory>

static QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static QByteArray segment(int marker, const QByteArray &payload)
{
    QByteArray data(4, '\0');
    data[0] = char(0xff);
    data[1] = char(marker);
    qToBigEndian<quint16>(quint16(payload.size() + 2), data.data() + 2);
    return data + payload;
}

static QByteArray withMarker(QByteArray jpeg, const QByteArray &marker)
{
    jpeg.insert(2, marker); // After the start-of-image marker.
    return jpeg;
}

static SaveSource openJpeg(const QString &path)
{
    return {loadImageFile(path).image, path, fileStamp(QFileInfo(path))};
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
    QByteArray untagged;
    QBuffer buffer(&untagged);
    detail.setColorSpace(QColorSpace::DisplayP3);
    if (!buffer.open(QIODevice::WriteOnly) || !detail.save(&buffer, "JPEG", 95))
        return 1;
    buffer.close();
    const QByteArray exif = QByteArray::fromHex(
        "ffe1002245786966000049492a0008000000010012010300010000000600000000000000");
    const auto original = withMarker(untagged, exif);
    const QString input = directory.filePath("photo.jpg");
    writeFixture(input, original);
    const auto rotated = openJpeg(input);
    check(rotated.image.size() == detail.size().transposed(), "oriented source");
    // An unrelated APP1 (such as XMP) can precede the EXIF segment.
    const auto xmp = QByteArrayLiteral("http://ns.adobe.com/xap/1.0/\0");
    const auto caption = segment(0xe1, xmp + "<dc:title>Photo</dc:title>");
    const auto mixed = directory.filePath("mixed.jpg");
    writeFixture(mixed, withMarker(original, caption));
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
    const auto saveJpeg = [&](const QByteArray &data, int turns = 0) {
        writeFixture(photo, data);
        auto src = openJpeg(photo);
        src.quarterTurns = turns;
        save(src, {output, 90, true}, &usedExif);
        const auto result = loadImageFile(output);
        check(result.imageCount == 1, "saved JPEG contains one image");
        const auto expected = src.rotatedImage();
        check((!turns || usedExif) ? result.image == expected : samePhoto(result.image, expected),
              "saved JPEG matches the displayed image");
        check(result.image.colorSpace() == src.image.colorSpace(), "saved JPEG retains ICC profile");
        return readFile(output);
    };
    // EXIF rotation should produce the same bytes as ordinary optimization
    // followed by changing the orientation, including when a turn cancels it.
    auto expected = bytes;
    const auto markerOffset = expected.indexOf(exif);
    if (markerOffset < 0)
        return 1;
    expected[markerOffset + 28] = 3;
    check(saveJpeg(original, 1) == expected && usedExif, "optimize before EXIF rotation");
    check(saveJpeg(bytes, 1) == expected && usedExif, "keep optimized scan data on a tie");

    // Camera document scans and multi-picture JPEGs can carry more images
    // after the primary scan. Discard both the images and their references.
    const auto second = readFile(low);
    const auto document = segment(0xe1, xmp + "<rdf:Description MiCamera:XMPMeta=\"&lt;docPhoto "
        "rawLength=&quot;" + QByteArray::number(second.size()) + "&quot;/&gt;\"/>");
    const auto mpf = segment(0xe2, QByteArrayLiteral("MPF\0"));
    const auto scan = withMarker(original, document) + second;
    check(saveJpeg(scan) == bytes && !usedExif, "optimize just the document scan");
    check(readFile(photo) == scan, "extracting the main image leaves the source intact");
    check(saveJpeg(scan, 1) == expected && usedExif, "omit embedded original on EXIF rotation");
    // Selecting a different image must change the source of lossless saves too.
    const auto sequence = second + QByteArray(4, '\0') + scan;
    writeFixture(photo, sequence);
    const auto selected = loadImageFile(photo, 1);
    check(selected.index == 1 && selected.imageCount == 3 && selected.image == rotated.image
              && selected.image.colorSpace() == rotated.image.colorSpace(),
          "selected image uses its own EXIF orientation and ICC profile");
    SaveSource extra{selected.image, photo, fileStamp(QFileInfo(photo)), 0, selected.index};
    save(extra, {output, 90, true});
    check(readFile(output) == bytes, "optimize only the selected JPEG");
    extra.quarterTurns = 1;
    save(extra, {output, 90, true}, &usedExif);
    check(readFile(output) == expected && usedExif, "rotate only the selected JPEG");
    for (int missing : {-1, selected.imageCount}) {
        extra.imageIndex = missing;
        check(!saveImage(extra, {output, 90, true}).isEmpty() && readFile(output) == expected,
              "missing selected image leaves the destination intact");
    }
    check(readFile(photo) == sequence, "selecting and exporting an image leaves its file intact");
    expected[markerOffset + 28] = 1;
    check(saveJpeg(original, -1) == expected && usedExif, "optimize when the turn cancels EXIF");
    check(saveJpeg(withMarker(bytes, mpf) + second + original) == bytes,
          "drop MPF and extra frames even when optimization cannot save space");
    const auto motion = segment(0xe1, xmp + "<rdf:Description GCamera:MotionPhoto=\"1\"/>");
    check(saveJpeg(withMarker(original, motion) + "video") == bytes,
          "omit appended video and its XMP reference");
    check(saveJpeg(withMarker(scan, caption)).contains(caption), "retain unrelated XMP");

    // Attach a real JPEG thumbnail to the EXIF directory, with or without
    // following metadata whose TIFF-relative offsets must stay valid.
    auto directories = exif.mid(4);
    directories[directories.size() - 4] = 26;
    directories += QByteArray::fromHex("020001020400010000003800000002020400010000000000000000000000");
    qToLittleEndian<quint32>(quint32(second.size()), directories.data() + directories.size() - 8);
    for (const auto &suffix : {QByteArray(), QByteArray("other metadata")}) {
        const auto preview = segment(0xe1, directories + second + suffix);
        const auto withPreview = withMarker(untagged, preview);
        const auto saved = saveJpeg(withPreview + second);
        check(!saved.contains(second) && saved.contains(exif.mid(4)) && saved.contains(suffix),
              "drop EXIF preview, retain primary fields");
        check(!saveJpeg(withPreview, 1).contains(second) && usedExif, "omit preview on EXIF fallback");
    }

    // Treat an unset orientation (0) like normal (1). Transpose works even
    // with incomplete blocks. A turn that cancels orientation needs no transform.
    for (const QSize size : {QSize(64, 48), QSize(63, 45)}) {
        check(detail.copy(QRect(QPoint(), size)).save(photo, "JPEG", 95), "rotation fixture");
        const auto raw = readFile(photo);
        for (int i = 0; i <= 8; ++i) {
            auto marker = exif;
            marker[28] = char(i);
            const auto saved = saveJpeg(withMarker(raw, marker), 1);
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
            auto data = saveJpeg(raw, 1);
            check(saveJpeg(withMarker(raw, mpf) + second, 1) == data && !usedExif,
                  "rotate just the primary MPF image physically");
            for (int i = 1; i < 4; ++i) {
                data = saveJpeg(data, 1);
                check(!usedExif, "four physical rotations");
            }
            writeFixture(photo, raw);
            check(openJpeg(output).image == openJpeg(photo).image, "four turns restore exact pixels");
        } else {
            const auto smaller = saveJpeg(raw);
            const auto tagged = saveJpeg(raw, -1);
            check(usedExif && QByteArray(tagged).remove(2, 36) == smaller,
                  "add EXIF to the smallest lossless JPEG");
            check(saveJpeg(withMarker(raw, mpf) + second, -1) == tagged && usedExif,
                  "add EXIF after removing the MPF index");
            auto upright = tagged;
            upright[2 + 29] = 1;
            check(saveJpeg(tagged, 1) == upright && usedExif, "update big-endian EXIF in place");
            auto unset = tagged;
            unset[2 + 29] = 0;
            check(saveJpeg(unset, -1) == tagged && usedExif, "replace zero big-endian orientation");
            const auto description = QByteArray::fromHex(
                "ffe100274578696600004d4d002a000000080001010e0002000000050000001a000000007465737400");
            const auto extended = saveJpeg(withMarker(raw, description), 2);
            check(usedExif && extended.contains(description.mid(18)) && extended.endsWith(smaller.mid(2)),
                  "preserve existing EXIF data when adding an orientation");
        }
    }

    // For 4:2:0, a clockwise turn requires complete rows of 16 pixels.
    // Counterclockwise needs complete columns instead.
    for (const QSize size : {QSize(63, 48), QSize(64, 45)}) {
        save({detail.copy(QRect(QPoint(), size)), png, {}}, {photo, 90});
        const auto raw = readFile(photo);
        saveJpeg(raw, 1);
        check(usedExif == (size.height() == 45), "clockwise partial blocks");
        saveJpeg(raw, 3);
        check(usedExif == (size.width() == 63), "counterclockwise partial blocks");
        saveJpeg(raw, 2);
        check(usedExif, "half turn requires both dimensions aligned");
    }

    auto tagged = original;
    tagged[2 + 28] = 3;
    const auto jfifThumbnail = QByteArray::fromHex("ffe000164a46494600010100000100010201010203040506");
    const auto jfxx = segment(0xe0, QByteArrayLiteral("JFXX\0\x10") + second);
    const auto previews = saveJpeg(withMarker(original, jfifThumbnail + jfxx) + second);
    check(!previews.contains(jfifThumbnail) && !previews.contains(second), "remove JFIF and JFXX thumbnails");
    const auto adobeExtra = QByteArray::fromHex("ffee001241646f62650064000000000174657374");
    // Private Adobe extensions and recoverable warnings both prevent optimization.
    for (const auto &extra : {adobeExtra, QByteArray(64, 'x')}) {
        const auto main = withMarker(original, extra);
        check(saveJpeg(main + second) == main && !usedExif, "trim before skipping unsafe rewrite");
        check(saveJpeg(main + second, 1) == withMarker(tagged, extra) && usedExif,
              "change only the main image orientation when optimization is skipped");
    }
    const auto nested = segment(0xfe, QByteArray::fromHex("12ffd934"));
    auto withNestedEnd = withMarker(bytes, adobeExtra);
    withNestedEnd.insert(withNestedEnd.size() - 2, nested);
    check(saveJpeg(withNestedEnd + second) == withNestedEnd, "skip end markers inside scan comments");
    const auto comment = segment(0xfe, QByteArrayLiteral("MPF\0"));
    // A comment before EXIF lets the optimizer move the JFIF marker to the front.
    const auto withComment = withMarker(original, comment);
    const auto reordered = saveJpeg(withComment, 1);
    check(usedExif && reordered.size() < withComment.size() && reordered.contains(comment)
              && reordered.contains(tagged.mid(2, exif.size())), "locate EXIF after marker reordering");
    // The thumbnail has its own orientation. Adding the primary tag must
    // leave the linked directory and its offset intact.
    const auto thumbnail = QByteArray::fromHex(
        "ffe1002845786966000049492a000800000000000e000000010012010300010000000600000000000000");
    writeFixture(photo, withMarker(untagged, thumbnail));
    auto inPlace = openJpeg(photo);
    check(inPlace.image.size() == detail.size(), "ignore thumbnail orientation");
    inPlace.quarterTurns = 1;
    save(inPlace, {photo, 90, true}, &usedExif);
    check(usedExif && readFile(photo).contains(thumbnail.mid(18))
              && openJpeg(photo).image == inPlace.rotatedImage(), "rotate in place with thumbnail");

    const auto full = QByteArray::fromHex("ffe1ffff4578696600004d4d002a00000008")
                          .leftJustified(65537, '\0');
    auto outOfRange = exif;
    outOfRange[28] = 9;
    const auto invalidExif = withMarker(untagged, outOfRange);
    check(saveJpeg(invalidExif + second) == invalidExif, "strip extra images even with invalid EXIF");
    writeFixture(photo, original.chopped(2));
    const auto incomplete = openJpeg(photo);
    check(!incomplete.image.isNull() && !saveImage(incomplete, {output, 90, true}).isEmpty()
              && readFile(output) == invalidExif, "reject missing JPEG end without replacing destination");
    for (const auto &header : {exif + exif, exif.left(10) + QByteArray(26, 'x'), full, outOfRange}) {
        writeFixture(photo, withMarker(untagged, header));
        auto unsafe = openJpeg(photo);
        unsafe.quarterTurns = 1;
        check(!unsafe.image.isNull() && !saveImage(unsafe, {output, 90, true}).isEmpty()
                  && readFile(output) == invalidExif, "reject unsafe orientation edits atomically");
    }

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
        const auto name = QFileInfo(path).fileName();
        if (name == "kollada_animation.webp" || name == "example.heic") {
            const auto first = loadImageFile(path);
            const auto second = loadImageFile(path, 1);
            check(first.index == 0 && first.imageCount == 2 && first.image == decoded,
                  "first image is the default");
            check(second.index == 1 && second.imageCount == 2 && second && second.image != first.image,
                  "second image is distinct");
            const auto missing = loadImageFile(path, 2);
            check(!missing && missing.index == 2 && !missing.error.isEmpty(),
                  "missing image does not fall back to first");
            if (name == "example.heic")
                check(reader.jumpToImage(1) && reader.read() == second.image
                          && reader.jumpToImage(0) && reader.read() == decoded,
                      "HEIF random access returns to primary");
            else
                check(reader.read() == second.image, "WebP selection composites previous frames");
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
