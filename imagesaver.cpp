// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "imageio.h"

#include <QColorSpace>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QSaveFile>
#include <QTransform>

#include <lib/jpegli/encode.h>

#include <algorithm>
#include <csetjmp>
#include <climits>

namespace {

QImage jpegPixels(QImage image)
{
    if (image.colorSpace().isValid() && image.colorSpace().colorModel() != QColorSpace::ColorModel::Rgb)
        image = image.convertedToColorSpace(QColorSpace::SRgb);
    if (!image.hasAlphaChannel())
        return image.convertToFormat(QImage::Format_RGB888);

    QImage rgb(image.size(), QImage::Format_RGB888);
    if (rgb.isNull())
        return {};
    rgb.setColorSpace(image.colorSpace());
    rgb.fill(Qt::white);
    QPainter(&rgb).drawImage(rgb.rect(), image);
    return rgb;
}

// Stream directly into the temporary file. Jpegli's default error handler
// exits the process, so keep the codec state outside the setjmp stack frame.
struct JpegliWriter {
    QSaveFile &file;
    jpeg_compress_struct codec{};
    jpeg_error_mgr errors{};
    unsigned char buffer[16384];
    jpeg_destination_mgr destination{buffer, sizeof(buffer)};
    std::jmp_buf recovery;
    char message[JMSG_LENGTH_MAX]{};

    ~JpegliWriter() { jpegli_destroy_compress(&codec); }

    void flush()
    {
        const auto count = qint64(sizeof(buffer) - destination.free_in_buffer);
        if (count && file.write(reinterpret_cast<const char *>(buffer), count) != count)
            std::longjmp(recovery, 1);
        destination.next_output_byte = buffer;
        destination.free_in_buffer = sizeof(buffer);
    }

    QString encode(const QImage &image, int quality)
    {
        if (quality < 1 || quality > 100)
            return QStringLiteral("JPEG quality must be between 1 and 100.");
        const QImage rgb = jpegPixels(image);
        if (rgb.isNull())
            return QStringLiteral("Cannot prepare the image for JPEG encoding.");
        const QByteArray profile = rgb.colorSpace().iccProfile();

        codec.err = jpegli_std_error(&errors);
        codec.client_data = this;
        errors.error_exit = [](j_common_ptr info) {
            auto *writer = static_cast<JpegliWriter *>(info->client_data);
            info->err->format_message(info, writer->message);
            std::longjmp(writer->recovery, 1);
        };
        if (setjmp(recovery))
            return message[0] ? QString::fromUtf8(message) : file.errorString();

        jpegli_create_compress(&codec);
        codec.mem->max_memory_to_use = long(std::min<qint64>(
            qint64(QImageReader::allocationLimit()) * 1024 * 1024, LONG_MAX));
        destination.init_destination = [](j_compress_ptr) {};
        destination.empty_output_buffer = [](j_compress_ptr info) -> boolean {
            static_cast<JpegliWriter *>(info->client_data)->flush();
            return TRUE;
        };
        destination.term_destination = [](j_compress_ptr info) {
            static_cast<JpegliWriter *>(info->client_data)->flush();
        };
        codec.dest = &destination;
        codec.image_width = rgb.width();
        codec.image_height = rgb.height();
        codec.input_components = 3;
        codec.in_color_space = JCS_RGB;
        jpegli_set_defaults(&codec);
        // Preserve fine colored edges at high quality.
        if (quality > 90) {
            codec.comp_info[0].h_samp_factor = 1;
            codec.comp_info[0].v_samp_factor = 1;
        }
        jpegli_set_quality(&codec, quality, TRUE);
        jpegli_start_compress(&codec, TRUE);
        if (!profile.isEmpty())
            jpegli_write_icc_profile(&codec, reinterpret_cast<const unsigned char *>(profile.constData()),
                                     unsigned(profile.size()));
        while (codec.next_scanline < codec.image_height) {
            auto *row = const_cast<uchar *>(rgb.constScanLine(int(codec.next_scanline)));
            if (jpegli_write_scanlines(&codec, &row, 1) != 1)
                return QStringLiteral("Could not write JPEG scanline.");
        }
        jpegli_finish_compress(&codec);
        return {};
    }
};

} // namespace

QImage SaveSource::rotatedImage() const
{
    return quarterTurns ? image.transformed(QTransform().rotate(90.0 * quarterTurns)) : image;
}

QString saveImage(const SaveSource &source, const SaveOptions &options, bool *usedExifOrientation)
{
    if (source.image.isNull())
        return QStringLiteral("No image to save.");
    const auto format = options.format();
    if (format.isEmpty())
        return QStringLiteral("Unsupported output format.");
    QSaveFile file(options.path);
    if (!file.open(QIODevice::WriteOnly))
        return file.errorString();
    bool exif = false;
    QString error;
    if (format == "jpeg" && options.optimizeJpeg) {
        error = writeLosslessJpeg(file, source, exif);
    } else {
        const QImage image = source.rotatedImage();
        if (image.isNull())
            return QStringLiteral("Cannot rotate the image for export.");
        if (format == "jpeg") {
            error = JpegliWriter{file}.encode(image, options.quality);
        } else {
            QImageWriter writer(&file, format);
            if (!writer.write(image))
                return writer.errorString();
        }
    }
    if (!error.isEmpty())
        return error;
    if (fileStamp(QFileInfo(options.path)) != options.destinationStamp)
        return QStringLiteral("The destination changed while saving. Choose the file again.");
    if (!file.commit())
        return file.errorString();
    if (usedExifOrientation)
        *usedExifOrientation = exif;
    return {};
}
