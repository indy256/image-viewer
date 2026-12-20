// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include <QColorSpace>
#include <QImageIOPlugin>
#include <QImageReader>
#include <QIODevice>
#include <QList>
#include <libheif/heif.h>
#include <cstring>
#include <memory>

namespace {
bool hasHeifSignature(QIODevice *device)
{
    if (!device || !device->isReadable())
        return false;
    const QByteArray header = device->peek(12);
    if (header.size() < 12 || header.mid(4, 4) != "ftyp")
        return false;
    // libheif's quick check omits generic HEIF and the compact 'mif3' AVIF brand.
    const QByteArray brand = header.mid(8, 4);
    return brand == "heic" || brand == "heix" || brand == "hevc" || brand == "hevx"
        || brand == "avif" || brand == "avis" || brand == "mif1" || brand == "mif2"
        || brand == "mif3" || brand == "msf1";
}

struct HeifLibrary
{
    heif_error error = heif_init(nullptr);
    ~HeifLibrary() { if (error.code == heif_error_Ok) heif_deinit(); }
};

class HeicHandler final : public QImageIOHandler
{
    using Context = std::unique_ptr<heif_context, decltype(&heif_context_free)>;
    mutable QByteArray bytes_; // Must outlive the libheif context.
    mutable Context context_{nullptr, heif_context_free};
    mutable QList<heif_item_id> ids_;
    int imageIndex_ = 0;
    bool read_ = false;

    bool open() const
    {
        if (context_)
            return true;
        static const HeifLibrary library;
        if (library.error.code != heif_error_Ok || !hasHeifSignature(device()))
            return false;
        // Bound both compressed input and decoded allocations before decoding.
        const int allocationLimit = QImageReader::allocationLimit();
        const quint64 budget = quint64(allocationLimit > 0 ? allocationLimit : 1024) * 1024 * 1024;
        bytes_ = device()->read(qint64(budget + 1));
        if (bytes_.isEmpty() || quint64(bytes_.size()) > budget)
            return false;
        Context context(heif_context_alloc(), heif_context_free);
        if (!context)
            return false;
        auto *limits = heif_context_get_security_limits(context.get());
        limits->max_image_size_pixels = budget / 8;
        limits->max_memory_block_size = budget;
        limits->max_total_memory = budget;
        heif_context_set_max_decoding_threads(context.get(), 0);
        if (heif_context_read_from_memory_without_copy(context.get(), bytes_.constData(),
                size_t(bytes_.size()), nullptr).code != heif_error_Ok)
            return false;

        // Key 1 always means the primary image, regardless of container order.
        heif_item_id primary;
        if (heif_context_get_primary_image_ID(context.get(), &primary).code != heif_error_Ok)
            return false;
        const int count = heif_context_get_number_of_top_level_images(context.get());
        ids_.resize(count);
        if (heif_context_get_list_of_top_level_image_IDs(context.get(), ids_.data(), count) != count)
            return false;
        ids_.removeOne(primary);
        ids_.prepend(primary);
        context_ = std::move(context);
        return true;
    }

public:
    bool canRead() const override { return context_ ? !read_ : hasHeifSignature(device()); }
    int imageCount() const override { return open() ? int(ids_.size()) : 0; }
    int currentImageNumber() const override { return imageIndex_; }

    bool jumpToImage(int index) override
    {
        if (index < 0 || index >= imageCount())
            return false;
        imageIndex_ = index;
        read_ = false;
        return true;
    }

    bool read(QImage *output) override
    {
        if (!output || read_ || !open())
            return false;
        heif_image_handle *rawHandle = nullptr;
        const auto handleError = heif_context_get_image_handle(context_.get(), ids_.at(imageIndex_), &rawHandle);
        std::unique_ptr<heif_image_handle, decltype(&heif_image_handle_release)>
            handle(rawHandle, heif_image_handle_release);
        if (handleError.code != heif_error_Ok || !handle)
            return false;
        const int width = heif_image_handle_get_width(handle.get());
        const int height = heif_image_handle_get_height(handle.get());
        const auto *limits = heif_context_get_security_limits(context_.get());
        if (width <= 0 || height <= 0 || quint64(width) * height > limits->max_image_size_pixels)
            return false;
        std::unique_ptr<heif_decoding_options, decltype(&heif_decoding_options_free)>
            options(heif_decoding_options_alloc(), heif_decoding_options_free);
        if (!options)
            return false;
        options->convert_hdr_to_8bit = true;
        options->num_codec_threads = 1;
        heif_image *rawImage = nullptr;
        const auto decodeError = heif_decode_image(handle.get(), &rawImage, heif_colorspace_RGB,
                                                   heif_chroma_interleaved_RGBA, options.get());
        std::unique_ptr<heif_image, decltype(&heif_image_release)>
            image(rawImage, heif_image_release);
        if (decodeError.code != heif_error_Ok || !image)
            return false;
        const QSize size(heif_image_get_width(image.get(), heif_channel_interleaved),
                         heif_image_get_height(image.get(), heif_channel_interleaved));
        QImage result;
        if (size.width() <= 0 || size.height() <= 0
            || quint64(size.width()) * size.height() > limits->max_image_size_pixels
            || !allocateImage(size, QImage::Format_RGBA8888, &result))
            return false;
        int stride = 0;
        const auto *pixels = heif_image_get_plane_readonly(image.get(), heif_channel_interleaved, &stride);
        const size_t rowBytes = size_t(size.width()) * 4;
        if (!pixels || stride < 0 || size_t(stride) < rowBytes)
            return false;
        for (int y = 0; y < size.height(); ++y)
            std::memcpy(result.scanLine(y), pixels + size_t(y) * stride, rowBytes);
        const size_t profileSize = heif_image_get_raw_color_profile_size(image.get());
        if (profileSize > 0 && profileSize <= limits->max_color_profile_size) {
            QByteArray profile(qsizetype(profileSize), Qt::Uninitialized);
            if (heif_image_get_raw_color_profile(image.get(), profile.data()).code == heif_error_Ok) {
                const auto colorSpace = QColorSpace::fromIccProfile(profile);
                if (colorSpace.isValid()) {
                    result.setColorSpace(colorSpace);
                    result.convertToColorSpace(QColorSpace::SRgb);
                }
            }
        }
        read_ = true;
        *output = std::move(result);
        return true;
    }
};
} // namespace

class HeicPlugin final : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QImageIOHandlerFactoryInterface" FILE "heicplugin.json")
public:
    Capabilities capabilities(QIODevice *device, const QByteArray &format) const override
    {
        if (format == "heic" || format == "heif" || format == "avif"
            || (format.isEmpty() && hasHeifSignature(device)))
            return CanRead;
        return {};
    }
    QImageIOHandler *create(QIODevice *device, const QByteArray &format = {}) const override
    {
        auto *handler = new HeicHandler;
        handler->setDevice(device);
        handler->setFormat(format);
        return handler;
    }
};

#include "heicplugin.moc"
