// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "imageio.h"

#include <QBuffer>
#include <QColorSpace>
#include <QDataStream>
#include <QFile>
#include <QImageReader>
#include <QScopeGuard>
#include <QTransform>
#include <QtEndian>
#include <turbojpeg.h>

#include <climits>
#include <cstring>
#include <utility>

namespace {

using namespace Qt::Literals::StringLiterals;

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

bool isAuxiliary(int marker, QByteArrayView data)
{
    // JFXX thumbnails, MPF indexes and camera XMP for an original, video or gain map.
    if (marker == 0xe0)
        return data.startsWith("JFXX\0"_ba);
    if (marker == 0xe2)
        return data.startsWith("MPF\0"_ba);
    return marker == 0xe1 && data.startsWith("http://ns.adobe.com/xap/1.0/")
        && ((data.contains("docPhoto") && data.contains("rawLength"))
            || data.contains(":MotionPhoto") || data.contains(":MicroVideo") || data.contains("hdrgm:"));
}

struct JpegHeader {
    bool validExif = true;
    bool canTransform = true;
    qsizetype tiff = 0; // TIFF start in the JPEG. Other offsets are TIFF-relative.
    quint32 size = 0;
    quint32 directory = 0;
    int entries = 0;
    int valueOffset = 0;
    int orientation = 1;
    bool littleEndian = false;

    QByteArrayView exifData(QByteArrayView jpeg) const
    {
        return jpeg.sliced(tiff, size);
    }

    // Consume one complete stream, including padding before the next one.
    qsizetype takeImage(QByteArrayView &remaining)
    {
        const auto end = scan(remaining);
        remaining = remaining.sliced(end);
        while (!remaining.isEmpty() && remaining.front() == '\0')
            remaining = remaining.sliced(1);
        return end;
    }

    bool prepareForSave(QByteArray &jpeg)
    {
        char *data = jpeg.data();
        const auto end = scan(jpeg, data);
        if (!end)
            return false;
        jpeg.truncate(end);
        if (validExif && tiff)
            removeThumbnail(jpeg);
        return true;
    }

    // Skip embedded thumbnails by marker length. Only export passes a
    // writable buffer to compact the retained spans through the first EOI.
    qsizetype scan(QByteArrayView jpeg, char *data = nullptr)
    {
        if (!jpeg.startsWith("\xff\xd8"))
            return 0;
        qsizetype from = 0, removed = 0;
        const auto discard = [&](qsizetype begin, qsizetype end) {
            if (removed)
                std::memmove(data + from - removed, data + from, size_t(begin - from));
            removed += end - begin;
            from = end;
        };
        bool sawFrame = false, sawScan = false;
        qsizetype pos = 2;
        while ((pos = jpeg.indexOf(char(0xff), pos)) >= 0) {
            while (pos < jpeg.size() && uchar(jpeg[pos]) == 0xff)
                ++pos;
            if (pos == jpeg.size())
                return 0;
            const auto start = pos - 1;
            const int marker = uchar(jpeg[pos++]);
            // Stuffed FF bytes, TEM and restart markers have no length.
            if (marker == 0 || marker == 1 || (marker >= 0xd0 && marker <= 0xd7))
                continue;
            if (marker == 0xd9) {
                discard(pos, jpeg.size());
                return sawScan ? jpeg.size() - removed : 0;
            }
            if (marker == 0xd8 || jpeg.size() - pos < 2)
                return 0;
            const int length = qFromBigEndian<quint16>(jpeg.data() + pos);
            if (length < 2 || length > jpeg.size() - pos)
                return 0;
            const auto payload = jpeg.sliced(pos + 2, length - 2);
            pos += length;
            // SOF markers describe the image itself. DHT, JPG and DAC in
            // the same range are tables or extensions, not image frames.
            if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc)
                sawFrame = payload.size() >= 9;
            if (marker == 0xda) {
                if (!sawFrame || payload.size() < 6)
                    return 0;
                sawScan = true;
                continue;
            }
            if (!sawScan && marker == 0xe1 && payload.startsWith("Exif\0\0"_ba)) {
                validExif = !tiff && readDirectory(payload.sliced(6));
                tiff = start + 10 - removed;
                continue;
            }
            if (!data)
                continue;
            if (isAuxiliary(marker, payload)) {
                discard(start, pos);
            } else if (marker == 0xe0 && payload.size() > 14 && payload.startsWith("JFIF\0"_ba)) {
                if (payload[12] && payload[13]) {
                    // Retain the JFIF density and clear the thumbnail dimensions.
                    qToBigEndian<quint16>(16, data + start + 2);
                    data[start + 16] = data[start + 17] = 0;
                    discard(start + 18, pos);
                } else {
                    canTransform = false;
                }
            } else if (marker == 0xee && payload.size() > 12 && payload.startsWith("Adobe")) {
                // libjpeg regenerates Adobe markers without private extensions.
                canTransform = false;
            }
        }
        return 0;
    }

    quint16 read16(const char *p) const
    {
        return littleEndian ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p);
    }

    quint32 read32(const char *p) const
    {
        return littleEndian ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
    }

    // Both EXIF directories use a 16-bit count followed by 12-byte entries.
    int entryCount(const char *p, quint32 offset, int trailingBytes = 0) const
    {
        if (offset < 8 || offset > size - 2)
            return -1;
        const int count = read16(p + offset);
        return offset + 2 + count * 12 + trailingBytes <= size ? count : -1;
    }

    bool readDirectory(QByteArrayView data)
    {
        size = quint32(data.size());
        if (size < 8)
            return false;
        littleEndian = data.startsWith("II");
        if (!littleEndian && !data.startsWith("MM"))
            return false;
        const char *p = data.data();
        directory = read32(p + 4);
        entries = entryCount(p, directory, 4); // Include the link to IFD1.
        if (read16(p + 2) != 42 || entries < 0)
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

    void removeThumbnail(QByteArray &jpeg)
    {
        char *p = jpeg.data() + tiff;
        const auto link = directory + 2 + entries * 12;
        const auto ifd = read32(p + link);
        const int count = entryCount(p, ifd);
        if (count <= 0)
            return;
        // IFD1 stores the thumbnail's TIFF-relative JPEG offset and byte count.
        quint32 offset = 0, length = 0;
        for (int i = 0; i < count; ++i) {
            const char *entry = p + ifd + 2 + 12 * i;
            if (read16(entry + 2) != 4 || read32(entry + 4) != 1)
                continue;
            const auto tag = read16(entry);
            if (tag == 0x0201)
                offset = read32(entry + 8);
            else if (tag == 0x0202)
                length = read32(entry + 8);
        }
        if (offset < 8 || offset > size || length < 4 || length > size - offset
            || (offset < link + 4 && offset + length > directory)
            || !QByteArrayView(p + offset, length).startsWith("\xff\xd8"))
            return;
        std::memset(p + link, 0, 4);
        if (offset + length == size) {
            size = offset;
            jpeg.remove(tiff + size, length);
            qToBigEndian<quint16>(size + 8, jpeg.data() + tiff - 8);
        } else {
            // Moving subsequent EXIF fields would invalidate their offsets.
            std::memset(p + offset, 0, length);
        }
    }

    bool setOrientation(QByteArray &jpeg, int newOrientation) const
    {
        if (valueOffset) {
            jpeg[tiff + valueOffset] = char(newOrientation);
            return true;
        }
        if (newOrientation == 1)
            return true;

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

// Skip only preceding images. The caller scans the selected one once,
// either to decode it or to remove auxiliary data for a lossless save.
QString readJpeg(const QString &path, int imageIndex, QByteArray &jpeg, const FileStamp *stamp = nullptr)
{
    if (imageIndex < 0)
        return QStringLiteral("Invalid image index.");
    const QString changed = QStringLiteral("The original JPEG changed. Reload it before saving.");
    if (stamp && fileStamp(QFileInfo(path)) != *stamp)
        return changed;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return file.errorString();
    jpeg = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return file.errorString();
    if (stamp && (jpeg.size() != stamp->first || fileStamp(QFileInfo(path)) != *stamp))
        return changed;

    QByteArrayView remaining(jpeg);
    for (int i = 0; i < imageIndex; ++i) {
        if (!JpegHeader{}.takeImage(remaining))
            return QStringLiteral("Cannot locate the selected JPEG image.");
    }
    jpeg.remove(0, jpeg.size() - remaining.size());
    return {};
}

QImage orientJpeg(QImage image, const JpegHeader &header)
{
    if (!header.validExif || header.orientation == 1)
        return image;
    const QImageIOHandler::Transformations orientation = orientations[header.orientation].display;
    image = std::move(image).mirrored(orientation.testFlag(QImageIOHandler::TransformationMirror),
                                      orientation.testFlag(QImageIOHandler::TransformationFlip));
    if (orientation.testFlag(QImageIOHandler::TransformationRotate90))
        image = image.transformed(QTransform().rotate(90));
    return image;
}

} // namespace

LoadedImage loadJpeg(const QString &path, int imageIndex)
{
    QByteArray jpeg;
    const QString error = readJpeg(path, imageIndex, jpeg);
    if (!error.isEmpty())
        return {imageIndex, error};

    JpegHeader header;
    QByteArrayView remaining(jpeg);
    int count = imageIndex + 1;
    if (const auto size = header.takeImage(remaining)) {
        while (JpegHeader{}.takeImage(remaining))
            ++count;
        jpeg.truncate(size);
    } else if (imageIndex) {
        // Only the primary image can be recovered from a truncated file.
        return {imageIndex, QStringLiteral("The requested JPEG image is missing.")};
    }

    const auto handle = tj3Init(TJINIT_DECOMPRESS);
    if (!handle)
        return {imageIndex, QStringLiteral("Cannot initialize JPEG decoder")};
    const auto cleanup = qScopeGuard([&] { tj3Destroy(handle); });
    const auto bytes = reinterpret_cast<const unsigned char *>(jpeg.constData());
    const int limit = QImageReader::allocationLimit();
    // A recoverable warning can accompany a successful decode.
    const auto failed = [handle](int status) {
        return status < 0 && tj3GetErrorCode(handle) != TJERR_WARNING;
    };
    if (tj3Set(handle, TJPARAM_MAXMEMORY, limit) < 0
        || tj3Set(handle, TJPARAM_SAVEMARKERS, 4) < 0
        || failed(tj3DecompressHeader(handle, bytes, size_t(jpeg.size()))))
        return {imageIndex, QString::fromUtf8(tj3GetErrorStr(handle))};

    QImage image;
    const int colorspace = tj3Get(handle, TJPARAM_COLORSPACE);
    if (tj3Get(handle, TJPARAM_PRECISION) != 8
        || colorspace == TJCS_CMYK || colorspace == TJCS_YCCK) {
        // Qt retains its handling of CMYK profiles and higher-precision samples.
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "jpeg");
        if (!reader.read(&image))
            return {imageIndex, reader.errorString()};
    } else {
        const int width = tj3Get(handle, TJPARAM_JPEGWIDTH);
        const int height = tj3Get(handle, TJPARAM_JPEGHEIGHT);
        if (width <= 0 || height <= 0 || width > INT_MAX / 4
            || (limit > 0 && quint64(width) * height * 4 > quint64(limit) * 1024 * 1024))
            return {imageIndex, QStringLiteral("JPEG exceeds image allocation limit")};
        image = QImage(width, height, QImage::Format_RGB32);
        if (image.isNull())
            return {imageIndex, QStringLiteral("Cannot allocate JPEG image")};
        const int format = Q_BYTE_ORDER == Q_LITTLE_ENDIAN ? TJPF_BGRA : TJPF_ARGB;
        if (failed(tj3Decompress8(handle, bytes, size_t(jpeg.size()), image.bits(),
                                  int(image.bytesPerLine()), format)))
            return {imageIndex, QString::fromUtf8(tj3GetErrorStr(handle))};
        unsigned char *profile = nullptr;
        size_t size = 0;
        if (tj3GetICCProfile(handle, &profile, &size) == 0 && profile)
            image.setColorSpace(QColorSpace::fromIccProfile(
                QByteArray(reinterpret_cast<const char *>(profile), qsizetype(size))));
        tj3Free(profile);
    }
    return {imageIndex, {}, orientJpeg(std::move(image), header), count};
}

QString writeLosslessJpeg(QIODevice &file, const SaveSource &source, bool &usedExifOrientation)
{
    if (!source.isJpeg())
        return QStringLiteral("Lossless optimization requires a JPEG source.");
    QByteArray jpeg;
    const QString error = readJpeg(source.path, source.imageIndex, jpeg, &source.stamp);
    if (!error.isEmpty())
        return error;
    JpegHeader header;
    if (!header.prepareForSave(jpeg))
        return QStringLiteral("Cannot locate the complete JPEG image.");

    const auto write = [&file](QByteArrayView bytes) {
        return file.write(bytes.data(), bytes.size()) == bytes.size() ? QString() : file.errorString();
    };
    const int turns = (source.quarterTurns % 4 + 4) % 4;
    const QString metadataError = QStringLiteral(
        "Cannot safely update this JPEG's orientation. Save as PNG or choose Re-encode with Jpegli.");
    if (!header.validExif)
        return turns ? metadataError : write(jpeg);
    int orientation = header.orientation;
    for (int i = 0; i < turns; ++i)
        orientation = orientations[orientation].clockwise;

    if (header.canTransform && turns && orientation != 1) {
        // A perfect physical transform includes the camera orientation.
        header.setOrientation(jpeg, 1);
        const JpegVariants rotated(jpeg, orientations[orientation].operation);
        if (!rotated.smallest.isEmpty())
            return write(rotated.smallest);
        header.canTransform = !rotated.warning;
    }

    // Unrotated coefficients can be optimized even with partial edge blocks.
    if (header.canTransform) {
        const JpegVariants optimized(jpeg, TJXOP_NONE);
        if (!turns && !optimized.warning && !optimized.error.isEmpty())
            return optimized.error;
        const auto best = optimized.smallest;
        if (!best.isEmpty() && best.size() < jpeg.size()) {
            if (!turns)
                return write(best);
            // Markers may move. Only reuse the optimized bytes with matching EXIF.
            JpegHeader next;
            if (next.scan(best) && next.validExif && next.exifData(best) == header.exifData(jpeg)) {
                jpeg.assign(best);
                header = next;
            }
        }
    }
    if (turns && !header.setOrientation(jpeg, orientation))
        return metadataError;
    usedExifOrientation = turns != 0;
    return write(jpeg);
}
