// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "imageio.h"

#include <QDataStream>
#include <QFile>
#include <QImageReader>
#include <QScopeGuard>
#include <QTransform>
#include <QtEndian>
#include <turbojpeg.h>

#include <utility>

namespace {

// Indexed by the EXIF orientation, including mirrored photos. A user turn
// happens after the orientation recorded by the camera.
struct Orientation {
    int clockwise;
    int operation;
    QImageIOHandler::Transformation display;
};
constexpr Orientation orientations[] = {
    {},
    {6, TJXOP_NONE,       QImageIOHandler::TransformationNone},
    {7, TJXOP_HFLIP,      QImageIOHandler::TransformationMirror},
    {8, TJXOP_ROT180,     QImageIOHandler::TransformationRotate180},
    {5, TJXOP_VFLIP,      QImageIOHandler::TransformationFlip},
    {2, TJXOP_TRANSPOSE,  QImageIOHandler::TransformationFlipAndRotate90},
    {3, TJXOP_ROT90,      QImageIOHandler::TransformationRotate90},
    {4, TJXOP_TRANSVERSE, QImageIOHandler::TransformationMirrorAndRotate90},
    {1, TJXOP_ROT270,     QImageIOHandler::TransformationRotate270},
};

// Keep offsets into the JPEG so the single SHORT for EXIF orientation in
// the primary TIFF directory (IFD0) can be updated in place.
struct JpegHeader {
    qsizetype scan = 0;
    bool multiPicture = false;
    bool extraMarkerData = false;
    qsizetype tiff = 0;
    int size = 0;
    int directory = 0;
    int entries = 0;
    int valueOffset = 0;
    int orientation = 1;
    bool littleEndian = false;

    QByteArrayView exifData(QByteArrayView jpeg) const
    {
        return jpeg.sliced(tiff, size);
    }

    bool read(QByteArrayView jpeg)
    {
        if (!jpeg.startsWith("\xff\xd8"))
            return false;
        // Only examine real markers before the first scan. In particular,
        // embedded thumbnails can contain their own EXIF headers.
        for (qsizetype pos = 2; pos < jpeg.size();) {
            pos = jpeg.indexOf(char(0xff), pos);
            if (pos < 0)
                return false;
            while (pos < jpeg.size() && uchar(jpeg[pos]) == 0xff)
                ++pos;
            if (pos == jpeg.size())
                return false;
            const int marker = uchar(jpeg[pos++]);
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
                continue;
            if (marker == 0xd9 || pos + 2 > jpeg.size())
                return false;
            const int length = qFromBigEndian<quint16>(jpeg.data() + pos);
            if (length < 2 || length > jpeg.size() - pos)
                return false;
            if (marker == 0xda) {
                scan = pos + length;
                return true;
            }
            const auto payload = jpeg.sliced(pos + 2, length - 2);
            // libjpeg can regenerate JFIF and Adobe markers, dropping any
            // thumbnail or private data after their fixed-size headers.
            if ((marker == 0xe0 && payload.size() > 14 && payload.startsWith(QByteArrayView("JFIF\0", 5)))
                || (marker == 0xee && payload.size() > 12 && payload.startsWith("Adobe")))
                extraMarkerData = true;
            if (marker == 0xe2 && payload.startsWith(QByteArrayView("MPF\0", 4)))
                multiPicture = true;
            if (marker == 0xe1 && payload.startsWith(QByteArrayView("Exif\0\0", 6))) {
                if (tiff)
                    return false;
                tiff = pos + 8;
                size = length - 8;
                if (!readDirectory(exifData(jpeg)))
                    return false;
            }
            pos += length;
        }
        return false;
    }

    quint16 read16(const char *p) const
    {
        return littleEndian ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p);
    }

    bool readDirectory(QByteArrayView data)
    {
        if (data.size() < 8)
            return false;
        littleEndian = data.startsWith("II");
        if (!littleEndian && !data.startsWith("MM"))
            return false;
        const auto read32 = [this](const char *p) {
            return littleEndian ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
        };
        const char *p = data.data();
        const auto offset = read32(p + 4);
        if (read16(p + 2) != 42 || offset < 8 || offset > quint32(size - 2))
            return false;
        directory = int(offset);
        entries = read16(p + directory);
        if (directory + 2 + entries * 12 + 4 > size)
            return false;
        for (int i = 0; i < entries; ++i) {
            const int entry = directory + 2 + 12 * i;
            if (read16(p + entry) != 0x0112)
                continue;
            if (valueOffset || read16(p + entry + 2) != 3 || read32(p + entry + 4) != 1)
                return false;
            orientation = read16(p + entry + 8);
            if (orientation > 8)
                return false;
            // Some writers use zero for an unset orientation. Keep the tag
            // location so rotation can replace it with a valid value.
            if (orientation == 0)
                orientation = 1;
            valueOffset = entry + 8 + (littleEndian ? 0 : 1);
        }
        return true;
    }

    bool setOrientation(QByteArray &jpeg, int newOrientation) const
    {
        if (valueOffset) {
            jpeg[tiff + valueOffset] = char(newOrientation);
            return true;
        }
        if (newOrientation == 1)
            return true;
        if (multiPicture)
            return false;

        // Create an APP1 or append a replacement IFD0 to the existing one.
        // Existing offsets (including MakerNote and thumbnail pointers) stay valid.
        const int newOffset = tiff ? size + (size & 1) : 8;
        const int length = 8 + newOffset + 2 + (entries + 1) * 12 + 4;
        if (length > 65535)
            return false;
        QByteArray appended(size & 1, '\0');
        QDataStream out(&appended, QIODevice::Append);
        out.setByteOrder(littleEndian ? QDataStream::LittleEndian : QDataStream::BigEndian);
        if (!tiff) {
            out << quint16(0xffe1) << quint16(length);
            out.writeRawData("Exif\0\0MM", 8);
            out << quint16(42) << quint32(newOffset);
        }
        out << quint16(entries + 1);
        // Copy all entries and the next-IFD pointer. A new IFD ends with a null pointer.
        const char *first = tiff ? jpeg.constData() + tiff + directory + 2 : "\0\0\0\0";
        int insert = 0;
        while (insert < entries * 12 && read16(first + insert) < 0x0112)
            insert += 12;
        out.writeRawData(first, insert);
        out << quint16(0x0112) << quint16(3) << quint32(1) << quint16(newOrientation) << quint16(0);
        out.writeRawData(first + insert, entries * 12 + 4 - insert);
        if (!tiff) {
            jpeg.insert(2, appended);
            return true;
        }
        jpeg.insert(tiff + size, appended);
        qToBigEndian<quint16>(length, jpeg.data() + tiff - 8);
        if (littleEndian)
            qToLittleEndian<quint32>(newOffset, jpeg.data() + tiff + 4);
        else
            qToBigEndian<quint32>(newOffset, jpeg.data() + tiff + 4);
        return true;
    }
};

// Both variants share one coefficient read. Keep their buffers alive until
// the selected output has been written or its EXIF header has been updated.
struct JpegVariants {
    Q_DISABLE_COPY_MOVE(JpegVariants)
    unsigned char *outputs[2]{};
    QByteArrayView smallest;
    QString error;
    bool warning = false;

    JpegVariants(QByteArrayView jpeg, int operation)
    {
        const auto handle = tj3Init(TJINIT_TRANSFORM);
        if (!handle) {
            error = QStringLiteral("Cannot initialize JPEG optimization.");
            return;
        }
        const auto cleanup = qScopeGuard([&] { tj3Destroy(handle); });
        if (tj3Set(handle, TJPARAM_MAXMEMORY, QImageReader::allocationLimit()) < 0) {
            error = QString::fromUtf8(tj3GetErrorStr(handle));
            return;
        }

        tjtransform transforms[2]{};
        transforms[0].op = transforms[1].op = operation;
        transforms[0].options = TJXOPT_OPTIMIZE | TJXOPT_PERFECT;
        transforms[1].options = TJXOPT_PROGRESSIVE | TJXOPT_PERFECT;
        size_t sizes[2]{};
        const auto *bytes = reinterpret_cast<const unsigned char *>(jpeg.data());
        if (tj3Transform(handle, bytes, jpeg.size(), 2, outputs, sizes, transforms) < 0) {
            warning = tj3GetErrorCode(handle) == TJERR_WARNING;
            error = QString::fromUtf8(tj3GetErrorStr(handle));
            return;
        }

        for (int i = 0; i < 2; ++i) {
            if (sizes[i] && (smallest.isEmpty() || sizes[i] < size_t(smallest.size())))
                smallest = QByteArrayView(outputs[i], qsizetype(sizes[i]));
        }
    }

    ~JpegVariants()
    {
        for (auto *output : outputs)
            tj3Free(output);
    }
};

} // namespace

QImage orientJpeg(QImage image, QByteArrayView jpeg)
{
    JpegHeader header;
    if (!header.read(jpeg) || header.orientation == 1)
        return image;
    const QImageIOHandler::Transformations orientation = orientations[header.orientation].display;
    image = std::move(image).mirrored(orientation.testFlag(QImageIOHandler::TransformationMirror),
                                      orientation.testFlag(QImageIOHandler::TransformationFlip));
    if (orientation.testFlag(QImageIOHandler::TransformationRotate90))
        image = image.transformed(QTransform().rotate(90));
    return image;
}

QString writeLosslessJpeg(QIODevice &file, const SaveSource &source, bool &usedExifOrientation)
{
    if (!source.isJpeg())
        return QStringLiteral("Lossless optimization requires a JPEG source.");
    const QString changed = QStringLiteral("The original JPEG changed. Reload it before saving.");
    if (fileStamp(QFileInfo(source.path)) != source.stamp)
        return changed;
    QFile input(source.path);
    if (!input.open(QIODevice::ReadOnly))
        return input.errorString();
    QByteArray jpeg = input.readAll();
    if (input.error() != QFileDevice::NoError)
        return input.errorString();
    if (jpeg.size() != source.stamp.first || fileStamp(QFileInfo(source.path)) != source.stamp)
        return changed;
    if (!jpeg.startsWith("\xff\xd8"))
        return QStringLiteral("The original file is not a JPEG.");

    const auto write = [&file](QByteArrayView bytes) {
        return file.write(bytes.data(), bytes.size()) == bytes.size() ? QString() : file.errorString();
    };
    const int turns = (source.quarterTurns % 4 + 4) % 4;
    JpegHeader header;
    const QString metadataError = QStringLiteral(
        "Cannot safely update this JPEG's orientation. Save as PNG or choose Re-encode with Jpegli.");
    if (!header.read(jpeg))
        return turns ? metadataError : write(jpeg);
    int orientation = turns ? header.orientation : 1;
    for (int i = 0; i < turns; ++i)
        orientation = orientations[orientation].clockwise;
    const auto writeWithOrientation = [&]() -> QString {
        if (turns) {
            if (!header.setOrientation(jpeg, orientation))
                return metadataError;
            usedExifOrientation = true;
        }
        return write(jpeg);
    };

    // Rewriting the primary JPEG would discard appended video or break MPF offsets.
    if (header.multiPicture || header.extraMarkerData
        || jpeg.indexOf("\xff\xd9", header.scan) != jpeg.size() - 2)
        return writeWithOrientation();

    if (turns && orientation != 1) {
        // A perfect physical transform includes the camera orientation.
        header.setOrientation(jpeg, 1);
        const JpegVariants rotated(jpeg, orientations[orientation].operation);
        if (!rotated.smallest.isEmpty())
            return write(rotated.smallest);
        if (rotated.warning)
            return writeWithOrientation();
    }

    // Optimize the unrotated coefficients for ordinary saves and EXIF turns.
    // Partial blocks are safe here because the transform does not move them.
    const JpegVariants optimized(jpeg, TJXOP_NONE);
    if (!turns && !optimized.warning && !optimized.error.isEmpty())
        return optimized.error;
    const auto best = optimized.smallest;
    if (best.isEmpty() || best.size() >= jpeg.size())
        return writeWithOrientation();
    if (!turns)
        return write(best);

    // Markers may move. Verify EXIF was preserved and use its new offsets
    // when reusing the input buffer for the smaller JPEG.
    JpegHeader next;
    if (next.read(best) && next.exifData(best) == header.exifData(jpeg)) {
        jpeg.assign(best);
        header = next;
    }
    return writeWithOrientation();
}
