// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "fileassociations.h"
#include "imageio.h"
#include "savedialog.h"
#include "updater.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QFileSystemWatcher>
#include <QIcon>
#include <QImageReader>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScreen>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <dwmapi.h>
#endif

class FullscreenCloseButton final : public QAbstractButton
{
public:
    explicit FullscreenCloseButton(QWidget *parent) : QAbstractButton(parent)
    {
        setFixedSize(43, 43);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setToolTip(tr("Close"));
        setAccessibleName(tr("Close"));
        hide();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), isDown() ? QColor(170, 35, 35) : QColor(40, 40, 40, 220));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(160, 160, 160), 1, Qt::SolidLine, Qt::RoundCap));
        painter.translate(width() / 2.0, height() / 2.0);
        painter.drawLine(QPointF(-7, -7), QPointF(7, 7));
        painter.drawLine(QPointF(7, -7), QPointF(-7, 7));
    }

    void leaveEvent(QEvent *event) override
    {
        hide();
        QAbstractButton::leaveEvent(event);
    }
};

class ImageViewer final : public QWidget
{
public:
    explicit ImageViewer(const QStringList &arguments)
    {
        resize(1000, 700);
        setMinimumSize(1, 1);
        setMouseTracking(true);
        copyAction_->setShortcuts(QKeySequence::Copy);
        saveAction_->setShortcuts(QKeySequence::SaveAs);
        rotateRightAction_->setShortcut(QKeySequence(Qt::Key_R));
        rotateLeftAction_->setShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_R));
        for (auto *action : {copyAction_, saveAction_, rotateRightAction_, rotateLeftAction_}) {
            action->setAutoRepeat(false);
            action->setShortcutVisibleInContextMenu(true);
        }
        updateImageActions();
        connect(&closeButton_, &QAbstractButton::clicked, this, &QWidget::close);
        notice_.setAlignment(Qt::AlignCenter);
        notice_.setAttribute(Qt::WA_TransparentForMouseEvents);
        notice_.setStyleSheet(QStringLiteral(
            "QLabel { color: white; background-color: rgba(40, 40, 40, 230);"
            " border-radius: 6px; padding: 10px 18px; }"));
        notice_.hide();
        noticeTimer_.setSingleShot(true);
        noticeTimer_.setInterval(2000);
        connect(&noticeTimer_, &QTimer::timeout, &notice_, &QWidget::hide);
        setWindowTitle(tr("Image Viewer %1").arg(QCoreApplication::applicationVersion()));
        qApp->installEventFilter(this);
        refreshTimer_.setSingleShot(true);
        refreshTimer_.setInterval(150);
        connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
                [this] { refreshTimer_.start(); });
        connect(&watcher_, &QFileSystemWatcher::fileChanged, this,
                [this] { refreshTimer_.start(); });
        connect(&refreshTimer_, &QTimer::timeout, this, [this] { refreshDirectory(); });
        if (arguments.size() != 2) {
            message_ = tr("Usage: iv <file.png|file.jpg|file.jp2|file.webp|file.heic|file.heif|file.avif>\n\n"
                          "Left / Right: previous / next file\n1-9: select an image in the current file\n"
                          "Ctrl + mouse wheel: zoom at the pointer\n"
                          "Right-button drag: move the image\nR / Shift+R: rotate clockwise / counterclockwise\n"
                          "Up / Down: increase / decrease temporary gamma\nF / Enter: toggle full screen\n"
                          "s: toggle temporary mild sharpening\nS (Shift+S): toggle temporary strong sharpening\n"
                          "%1: copy image\n%2: save as JPEG or PNG\nEsc: exit")
                           .arg(copyAction_->shortcut().toString(QKeySequence::NativeText),
                                saveAction_->shortcut().toString(QKeySequence::NativeText));
            return;
        }

        openFile(arguments.at(1));
    }

    void openFile(const QString &path)
    {
        const QFileInfo initial(path);
        if (!initial.isFile() || imageFormat(initial).isEmpty()) {
            setImage({});
            message_ = tr("Not a supported image file (PNG, JPEG, JP2, WebP, HEIC/HEIF or AVIF): %1").arg(path);
            update();
            return;
        }

        refreshTimer_.stop();
        if (directory_ != initial.absolutePath()) {
            const QStringList watchedPaths = watcher_.directories() + watcher_.files();
            if (!watchedPaths.isEmpty())
                watcher_.removePaths(watchedPaths);
            cache_.clear();
            files_.clear();
            stamps_.clear();
            index_ = -1;
            directory_ = initial.absolutePath();
        }
        refreshDirectory(initial.absoluteFilePath());
    }

    void enterFullScreen()
    {
        if (isFullScreen())
            return;
        windowedState_ = windowState();
        windowedGeometry_ = isMaximized() ? normalGeometry() : geometry();
#ifdef Q_OS_WIN
        // Windows needs an explicit frameless hint to cover the screen edges.
        // Other platforms let the window manager handle fullscreen decorations.
        // QWindow flags preserve the native window and mouse click tracking.
        winId();
        windowHandle()->setFlag(Qt::FramelessWindowHint, true);
#endif
        showFullScreen();
        refreshNativeFrame();
    }

    void toggleFullScreen()
    {
        windowDragStart_.reset();
        imageDrag_.reset();
        if (isFullScreen()) {
            showNormal();
#ifdef Q_OS_WIN
            windowHandle()->setFlag(Qt::FramelessWindowHint, false);
#endif
            refreshNativeFrame();
            restoreWindowedGeometry();
            if (windowedState_.testFlag(Qt::WindowMaximized))
                showMaximized();
            fitWindowToImage();
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
            // Restore focus after Qt processes the windowed-mode changes.
            QTimer::singleShot(0, this, [this] {
                if (!isVisible() || isFullScreen())
                    return;
#ifdef Q_OS_MACOS
                // Cocoa must not steal focus from another application.
                if (QGuiApplication::applicationState() != Qt::ApplicationActive)
                    return;
#elif defined(Q_OS_LINUX)
                raise();
#endif
                activateWindow();
                setFocus(Qt::OtherFocusReason);
            });
#endif
        } else {
            enterFullScreen();
        }
    }

    ~ImageViewer() override
    {
        // Both decoders and the save worker may post results to this widget.
        workers_.waitForDone();
    }

private:
    void showContextMenu(const QPoint &globalPosition)
    {
        windowDragStart_.reset();
        imageDrag_.reset();
        closeButton_.hide();
        QMenu menu(this);
        const bool hasImage = bool(current_);
        auto *fullscreen = menu.addAction(tr("Fullscreen\tF / Enter"), this,
                                         &ImageViewer::toggleFullScreen);
        fullscreen->setCheckable(true);
        fullscreen->setChecked(isFullScreen());
        menu.addSeparator();
        menu.addAction(tr("Previous image\tLeft"), this, [this] { navigate(-1); })
            ->setEnabled(index_ > 0);
        menu.addAction(tr("Next image\tRight"), this, [this] { navigate(1); })
            ->setEnabled(index_ >= 0 && index_ + 1 < files_.size());
        menu.addAction(copyAction_);
        menu.addAction(saveAction_);
        menu.addSeparator();
        menu.addAction(rotateRightAction_);
        menu.addAction(rotateLeftAction_);
        menu.addAction(tr("Reset zoom"), this, [this] {
            view_ = {};
            updateImageView();
        })->setEnabled(hasImage && (view_.zoom != 1.0 || !view_.offset.isNull()));
        auto *sharpening = menu.addMenu(tr("Sharpening"));
        sharpening->setEnabled(hasImage);
        auto addSharpening = [this, sharpening](const QString &label, Sharpening value) {
            auto *action = sharpening->addAction(label, this, [this, value] {
                setSharpening(value);
            });
            action->setCheckable(true);
            action->setChecked(sharpening_ == value);
        };
        addSharpening(tr("Off"), Sharpening::Off);
        addSharpening(tr("Mild\ts"), Sharpening::Mild);
        addSharpening(tr("Strong\tShift+S"), Sharpening::Strong);
        auto *gamma = menu.addMenu(tr("Gamma (%1)").arg(gammaTenths_ / 10.0, 0, 'f', 1));
        gamma->setEnabled(hasImage);
        gamma->addAction(tr("Increase\tUp"), this, [this] { setGamma(gammaTenths_ + 1); })
            ->setEnabled(gammaTenths_ < 40);
        gamma->addAction(tr("Decrease\tDown"), this, [this] { setGamma(gammaTenths_ - 1); })
            ->setEnabled(gammaTenths_ > 1);
        gamma->addAction(tr("Reset to 1.0"), this, [this] { setGamma(10); })
            ->setEnabled(gammaTenths_ != 10);
        menu.addSeparator();
        menu.addAction(tr("Register file types"), this, &ImageViewer::registerFileTypes);
        menu.addAction(tr("Update to latest version"), this, [this] {
            const QString path = index_ >= 0 ? files_.at(index_) : QString();
            if (updateToLatestVersion(this, path))
                QCoreApplication::quit();
        });
        menu.addAction(tr("Exit\tEsc"), this, &QWidget::close);
        menu.exec(globalPosition);
    }

protected:
    void contextMenuEvent(QContextMenuEvent *event) override
    {
        // The right-button release decides whether to open a menu on every platform.
        event->accept();
        if (event->reason() != QContextMenuEvent::Mouse) {
            showContextMenu(event->reason() == QContextMenuEvent::Keyboard
                                ? mapToGlobal(rect().center()) : event->globalPos());
        }
    }

    void resizeEvent(QResizeEvent *event) override
    {
        adjustedImage_ = QImage();
        closeButton_.move(width() - closeButton_.width(), 0);
        closeButton_.hide();
        positionNotice();
        QWidget::resizeEvent(event);
    }

    void changeEvent(QEvent *event) override
    {
        if (event->type() == QEvent::WindowStateChange)
            closeButton_.hide();
        QWidget::changeEvent(event);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == qApp && event->type() == QEvent::FileOpen) {
            const auto *openEvent = static_cast<QFileOpenEvent *>(event);
            if (!openEvent->url().isLocalFile())
                return false;
            openFile(openEvent->url().toLocalFile());
            if (isMinimized())
                showNormal();
            raise();
            activateWindow();
            setFocus(Qt::OtherFocusReason);
            event->accept();
            return true;
        }
        return QWidget::eventFilter(object, event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::RightButton) {
            windowDragStart_.reset();
            imageDrag_ = ImageDrag{event->position()};
        } else if (event->button() == Qt::LeftButton) {
            windowDragStart_ = isFullScreen() ? std::nullopt
                                              : std::optional{event->position().toPoint()};
        } else {
            QWidget::mousePressEvent(event);
            return;
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        closeButton_.setVisible(isFullScreen() && event->buttons() == Qt::NoButton
                                && closeButton_.geometry().contains(event->position().toPoint()));
        if (imageDrag_ && event->buttons().testFlag(Qt::RightButton)) {
            dragImageTo(event->position());
            event->accept();
            return;
        }
        if (windowDragStart_ && event->buttons().testFlag(Qt::LeftButton)
            && (event->position().toPoint() - *windowDragStart_).manhattanLength()
                   >= QApplication::startDragDistance()) {
            windowDragStart_.reset();
            if (!isFullScreen() && windowHandle() && windowHandle()->startSystemMove()) {
                event->accept();
                return;
            }
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::RightButton) {
            event->accept();
            if (imageDrag_) {
                dragImageTo(event->position());
                const bool clicked = !imageDrag_->started;
                imageDrag_.reset();
                if (clicked)
                    showContextMenu(event->globalPosition().toPoint());
            }
            return;
        }
        if (event->button() == Qt::LeftButton)
            windowDragStart_.reset();
        QWidget::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            toggleFullScreen();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() >= Qt::Key_1 && event->key() <= Qt::Key_9
            && (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::KeypadModifier)) {
            if (!event->isAutoRepeat())
                selectImage(event->key() - Qt::Key_1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
            setGamma(gammaTenths_ + (event->key() == Qt::Key_Up ? 1 : -1));
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_S
            && (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::ShiftModifier)) {
            if (!event->isAutoRepeat() && current_) {
                const bool uppercase = event->text().isEmpty()
                    ? event->modifiers().testFlag(Qt::ShiftModifier)
                    : event->text() == QLatin1String("S");
                const Sharpening requested = uppercase ? Sharpening::Strong : Sharpening::Mild;
                setSharpening(sharpening_ == requested ? Sharpening::Off : requested);
            }
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_F || event->key() == Qt::Key_Return
            || event->key() == Qt::Key_Enter) {
            if (!event->isAutoRepeat())
                toggleFullScreen();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            event->accept();
            close();
            return;
        }
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
            navigate(event->key() == Qt::Key_Right ? 1 : -1);
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void wheelEvent(QWheelEvent *event) override
    {
        const int delta = event->angleDelta().y();
        if (event->modifiers().testFlag(Qt::ControlModifier)) {
            wheelRemainder_ = 0;
            if (delta != 0)
                zoomAt(std::pow(1.2, delta / 120.0), event->position());
            event->accept();
            return;
        }
        if (delta == 0) {
            event->ignore();
            return;
        }
        // Accumulate high-resolution wheel events into standard 120-unit notches.
        if ((delta > 0 && wheelRemainder_ < 0) || (delta < 0 && wheelRemainder_ > 0))
            wheelRemainder_ = 0;
        wheelRemainder_ += delta;
        const qsizetype steps = wheelRemainder_ / 120;
        wheelRemainder_ %= 120;
        if (steps != 0)
            navigate(-steps);
        event->accept();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(28, 28, 28));
        if (!current_) {
            painter.setPen(Qt::white);
            painter.drawText(rect().adjusted(24, 24, -24, -24),
                             Qt::AlignCenter | Qt::TextWordWrap, message_);
            return;
        }

        const QSizeF fitted = QSizeF(displaySize()).scaled(QSizeF(size()), Qt::KeepAspectRatio);
        QRectF target(QPointF(), fitted * view_.zoom);
        target.moveCenter(imageCenter());
        if (sharpening_ != Sharpening::Off || gammaTenths_ != 10) {
            // Process only visible pixels, so zoom cannot allocate oversized buffers.
            const QRectF visible = target.intersected(QRectF(rect()));
            if (visible.isEmpty())
                return;
            const QSize pixels = (visible.size() * devicePixelRatioF()).toSize().expandedTo(QSize(1, 1));
            if (adjustedImage_.size() != pixels) {
                adjustedImage_ = QImage(pixels, QImage::Format_ARGB32);
                adjustedImage_.fill(Qt::transparent);
                {
                    QPainter adjustedPainter(&adjustedImage_);
                    adjustedPainter.scale(pixels.width() / visible.width(),
                                          pixels.height() / visible.height());
                    adjustedPainter.translate(-visible.topLeft());
                    drawImage(adjustedPainter, target);
                }
                if (sharpening_ != Sharpening::Off)
                    adjustedImage_ = sharpen(adjustedImage_, sharpening_);
                if (gammaTenths_ != 10)
                    adjustGamma(adjustedImage_, gammaTenths_);
            }
            if (!adjustedImage_.isNull()) {
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(visible, adjustedImage_);
                return;
            }
        }
        drawImage(painter, target);
    }

private:
    enum class Sharpening { Off, Mild, Strong };

    struct ImageDrag {
        QPointF position;
        bool started = false;
    };

    struct ImageView {
        double zoom = 1.0;
        QPointF offset;
    };

    QSize displaySize() const
    {
        return quarterTurns_ % 2 ? current_.image.size().transposed() : current_.image.size();
    }

    void drawImage(QPainter &painter, const QRectF &target) const
    {
        // Bilinear filtering can change pixel values even on a 1:1 quarter-turn.
        const QSizeF pixels = painter.deviceTransform().mapRect(target).size();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, pixels != QSizeF(displaySize()));
        // Rotate at paint time so the full-resolution cache stays untouched.
        if (!quarterTurns_) {
            painter.drawImage(target, current_.image);
            return;
        }
        painter.save();
        painter.translate(target.center());
        painter.rotate(90 * quarterTurns_);
        QRectF local(QPointF(), quarterTurns_ % 2 ? target.size().transposed() : target.size());
        local.moveCenter(QPointF());
        painter.drawImage(local, current_.image);
        painter.restore();
    }

    void rotate(int direction)
    {
        quarterTurns_ = (quarterTurns_ + direction + 4) % 4;
        view_ = {};
        imageDrag_.reset();
        updateTitle(QFileInfo(files_.at(index_)));
        updateImageView();
    }

    void dragImageTo(const QPointF &position)
    {
        const QPointF delta = position - imageDrag_->position;
        if (!imageDrag_->started && delta.manhattanLength() < QApplication::startDragDistance())
            return;
        imageDrag_ = ImageDrag{position, true};
        if (current_ && !delta.isNull()) {
            view_.offset += delta;
            updateImageView();
        }
    }

    QPointF imageCenter() const
    {
        return QRectF(rect()).center() + view_.offset;
    }

    void zoomAt(double factor, const QPointF &anchor)
    {
        if (!current_)
            return;
        const double zoom = std::clamp(view_.zoom * factor, 0.1, 8.0);
        if (qFuzzyCompare(zoom, view_.zoom))
            return;
        view_.offset += (imageCenter() - anchor) * (zoom / view_.zoom - 1.0);
        view_.zoom = zoom;
        updateImageView();
    }

    void updateImageView()
    {
        adjustedImage_ = QImage();
        update();
    }

    void updateImageActions()
    {
        for (auto *action : {copyAction_, rotateRightAction_, rotateLeftAction_})
            action->setEnabled(bool(current_));
        saveAction_->setEnabled(current_ && !saving_);
    }

    SaveSource currentSource() const
    {
        const QString &path = files_.at(index_);
        return {current_.image, path, stamps_.value(path), quarterTurns_, current_.index};
    }

    void copyImage()
    {
        const QImage image = currentSource().rotatedImage();
        if (image.isNull()) {
            showNotice(tr("Could not rotate image"));
            return;
        }
        QApplication::clipboard()->setImage(image);
        showNotice(tr("Image copied"));
    }

    void saveAs()
    {
        // Folder changes and file-open events can arrive during a modal dialog.
        const SaveSource source = currentSource();
        const auto options = chooseSaveOptions(this, source);
        if (!options)
            return;
        saving_ = true;
        updateImageActions();
        workers_.start([this, source, options = *options] {
            bool usedExif = false;
            const QString error = saveImage(source, options, &usedExif);
            QMetaObject::invokeMethod(this, [this, error, usedExif, destination = options.path] {
                saving_ = false;
                updateImageActions();
                if (!error.isEmpty()) {
                    QMessageBox::warning(this, tr("Save As"), tr("Could not save %1\n%2")
                                         .arg(QDir::toNativeSeparators(destination), error));
                    return;
                }
                showNotice(usedExif ? tr("Saved with EXIF orientation") : tr("Image saved"));
            }, Qt::QueuedConnection);
        }, 1);
    }

    void registerFileTypes()
    {
        const QString error = registerImageFileTypes();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, tr("Register file types"), error);
            return;
        }
        QString message = tr("Image Viewer is registered for PNG, JPEG, JPEG 2000, WebP, HEIC/HEIF and AVIF.\n\n");
#ifdef Q_OS_WIN
        message += tr("Choose Image Viewer in Open with, or in Settings > Apps > Default apps to make it your default viewer.");
#elif defined(Q_OS_MACOS)
        message += tr("To make it the default, select an image in Finder, open Get Info, choose iv under Open with, and click Change All.");
#else
        message += tr("Choose Image Viewer in your file manager's Open With menu to make it the default viewer.");
#endif
        QMessageBox::information(this, tr("Register file types"), message);
    }

    void showNotice(const QString &text)
    {
        notice_.setText(text);
        positionNotice();
        notice_.show();
        notice_.raise();
        noticeTimer_.start();
    }

    void positionNotice()
    {
        notice_.adjustSize();
        notice_.move(std::max(0, (width() - notice_.width()) / 2),
                     std::max(0, height() - notice_.height() - 24));
    }

    void setSharpening(Sharpening value)
    {
        if (!current_ || sharpening_ == value)
            return;
        sharpening_ = value;
        updateImageView();
    }

    void setGamma(int value)
    {
        value = std::clamp(value, 1, 40);
        if (!current_ || gammaTenths_ == value)
            return;
        gammaTenths_ = value;
        updateImageView();
    }

    static void adjustGamma(QImage &image, int gammaTenths)
    {
        // Apply output = input^(1/gamma) to straight color channels, leaving
        // alpha unchanged. A lookup table avoids a power operation per channel.
        image = image.convertToFormat(QImage::Format_ARGB32);
        std::array<int, 256> levels;
        for (int value = 0; value < 256; ++value)
            levels[value] = qRound(255.0 * std::pow(value / 255.0, 10.0 / gammaTenths));
        for (int y = 0; y < image.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const QRgb pixel = row[x];
                row[x] = qRgba(levels[qRed(pixel)], levels[qGreen(pixel)],
                               levels[qBlue(pixel)], qAlpha(pixel));
            }
        }
    }

    static QImage sharpen(const QImage &image, Sharpening sharpening)
    {
        const QImage source = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QImage result = source.copy();
        if (source.isNull() || result.isNull())
            return {};
        // Four-neighbor unsharp mask, with replicated image edges. Strong mode
        // doubles the detail boost, always using the original display image.
        // Preserve alpha and keep premultiplied color channels within its range.
        const int strength = sharpening == Sharpening::Strong ? 2 : 1;
        for (int y = 0; y < source.height(); ++y) {
            const auto *above = reinterpret_cast<const QRgb *>(source.constScanLine(std::max(0, y - 1)));
            const auto *row = reinterpret_cast<const QRgb *>(source.constScanLine(y));
            const auto *below = reinterpret_cast<const QRgb *>(source.constScanLine(std::min(source.height() - 1, y + 1)));
            auto *output = reinterpret_cast<QRgb *>(result.scanLine(y));
            for (int x = 0; x < source.width(); ++x) {
                const QRgb center = row[x];
                const QRgb left = row[std::max(0, x - 1)];
                const QRgb right = row[std::min(source.width() - 1, x + 1)];
                const int alpha = qAlpha(center);
                const auto channel = [&](int shift) {
                    const auto value = [shift](QRgb pixel) { return int((pixel >> shift) & 255); };
                    const int detail = 4 * value(center) - value(left) - value(right)
                        - value(above[x]) - value(below[x]);
                    return std::clamp((2 * value(center) + strength * detail + 1) / 2,
                                      0, alpha);
                };
                output[x] = qRgba(channel(16), channel(8), channel(0), alpha);
            }
        }
        return result;
    }

    void navigate(qsizetype offset)
    {
        if (index_ < 0 || files_.isEmpty())
            return;
        const qsizetype next = std::clamp(index_ + offset, qsizetype(0), files_.size() - 1);
        if (next != index_) {
            index_ = next;
            loadImage();
        }
    }

    void selectImage(int imageIndex)
    {
        if (imageIndex >= current_.imageCount)
            return;
        // Leave the current image visible until its replacement is ready.
        if (imageIndex && imageIndex != extra_.index) {
            requestedImage_ = imageIndex;
            preload();
            return;
        }
        if (imageIndex == current_.index)
            requestedImage_ = 0;
        else
            showImage(imageIndex ? extra_ : cache_.value(files_.at(index_)));
    }

    void refreshDirectory(const QString &preferredPath = {})
    {
        const QString selected = !preferredPath.isEmpty() ? preferredPath
            : index_ >= 0 ? files_.at(index_) : QString();
        QStringList files;
        QMap<QString, FileStamp> stamps;
        const auto entries = QDir(directory_).entryInfoList(
            QDir::Files | QDir::Hidden, QDir::NoSort);
        for (const auto &entry : entries) {
            if (!imageFormat(entry).isEmpty()) {
                const QString path = entry.absoluteFilePath();
                files.append(path);
                stamps.insert(path, fileStamp(entry));
            }
        }
        std::sort(files.begin(), files.end(), [](const QString &a, const QString &b) {
            const auto left = QFileInfo(a).fileName();
            const auto right = QFileInfo(b).fileName();
            const int order = QString::compare(left, right, Qt::CaseInsensitive);
            return order == 0 ? left < right : order < 0;
        });
        if (!watcher_.directories().contains(directory_) && QDir(directory_).exists())
            watcher_.addPath(directory_);
        // File watches detect ongoing writes; directory watches detect new files
        // and let us reattach watches after atomic file replacement.
        const QStringList watchedFiles = watcher_.files();
        const QSet<QString> watched(watchedFiles.begin(), watchedFiles.end());
        QStringList added, removed;
        for (const QString &path : files) {
            if (!watched.contains(path))
                added.append(path);
        }
        for (const QString &path : watchedFiles) {
            if (!stamps.contains(path))
                removed.append(path);
        }
        if (!removed.isEmpty())
            watcher_.removePaths(removed);
        if (!added.isEmpty())
            watcher_.addPaths(added);
        if (files == files_ && stamps == stamps_ && preferredPath.isEmpty())
            return;
        cache_.removeIf([&](auto it) { return stamps.value(it.key()) != stamps_.value(it.key()); });
        const qsizetype previousIndex = index_;
        files_ = std::move(files);
        stamps_ = std::move(stamps);
        index_ = files_.indexOf(selected);
#ifdef Q_OS_WIN
        if (index_ < 0) {
            for (qsizetype i = 0; i < files_.size(); ++i) {
                if (files_.at(i).compare(selected, Qt::CaseInsensitive) == 0) {
                    index_ = i;
                    break;
                }
            }
        }
#endif
        if (files_.isEmpty()) {
            index_ = -1;
            setImage({});
            message_ = tr("No PNG, JPEG, JP2, WebP, HEIC/HEIF or AVIF files in this folder. Waiting for images...");
            setWindowTitle(tr("Image Viewer %1").arg(QCoreApplication::applicationVersion()));
            update();
            return;
        }
        if (index_ < 0)
            index_ = std::clamp(previousIndex, qsizetype(0), files_.size() - 1);
        loadImage(preferredPath.isEmpty() && files_.at(index_) == selected);
    }

    void restoreWindowedGeometry()
    {
        // Restore client geometry after Windows has recalculated the frame.
        // Restoring before that subtracts the decoration size on every cycle.
        setGeometry(windowedGeometry_);
#ifdef Q_OS_WIN
        const HWND handle = reinterpret_cast<HWND>(winId());
        RECT client{}, outer{};
        GetClientRect(handle, &client);
        GetWindowRect(handle, &outer);
        const qreal scale = devicePixelRatioF();
        SetWindowPos(handle, nullptr, 0, 0,
                     outer.right - outer.left + qRound(windowedGeometry_.width() * scale)
                         - (client.right - client.left),
                     outer.bottom - outer.top + qRound(windowedGeometry_.height() * scale)
                         - (client.bottom - client.top),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
#endif
    }

    void refreshNativeFrame()
    {
#ifdef Q_OS_WIN
        // Keep the native window alive so mouse activation and click tracking
        // survive mode changes. Explicitly recalculate its non-client frame.
        const HWND handle = reinterpret_cast<HWND>(winId());
        LONG_PTR style = GetWindowLongPtr(handle, GWL_STYLE);
        if (isFullScreen())
            style &= ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME);
        else
            style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
        SetWindowLongPtr(handle, GWL_STYLE, style);
        // DWM can draw a separate thin border even without WS_BORDER.
        const DWMNCRENDERINGPOLICY rendering = isFullScreen()
            ? DWMNCRP_DISABLED : DWMNCRP_USEWINDOWSTYLE;
        DwmSetWindowAttribute(handle, DWMWA_NCRENDERING_POLICY,
                             &rendering, sizeof(rendering));
        // Windows 11 border-color attribute; older Windows ignores it.
        // Numeric constants also support the older local MinGW headers.
        constexpr DWORD borderColorAttribute = 34; // DWMWA_BORDER_COLOR
        const COLORREF borderColor = isFullScreen() ? 0xfffffffe : 0xffffffff;
        DwmSetWindowAttribute(handle, borderColorAttribute,
                             &borderColor, sizeof(borderColor));
        constexpr DWORD cornerPreferenceAttribute = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
        const DWORD cornerPreference = isFullScreen() ? 1 : 0; // DONOTROUND / DEFAULT
        DwmSetWindowAttribute(handle, cornerPreferenceAttribute,
                             &cornerPreference, sizeof(cornerPreference));
        SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
                         | SWP_FRAMECHANGED);
        if (!isFullScreen()) {
            // Re-enabling DWM decorations does not refresh their active state.
            // Redraw the caption using actual focus without activating the app.
            SendMessage(handle, WM_NCACTIVATE, GetForegroundWindow() == handle, 0);
        }
#endif
    }

    void fitWindowToImage()
    {
        if (!fitPending_ || isFullScreen() || !current_)
            return;
        const QRect area = screen()->availableGeometry();
        const QSize decoration = frameGeometry().size() - size();
        // Leave desktop space around the initial image-sized window.
        const QSize initialBounds(qRound(area.width() * 0.85),
                                  qRound(area.height() * 0.85));
        const QSize available = (initialBounds - decoration).expandedTo(QSize(1, 1));
        QSize desired = displaySize();
        if (desired.width() > available.width() || desired.height() > available.height())
            desired.scale(available, Qt::KeepAspectRatio);
        resize(desired.expandedTo(QSize(1, 1)));
        QRect frame = frameGeometry();
        frame.moveCenter(area.center());
        frame.moveLeft(std::clamp(frame.left(), area.left(),
                                 std::max(area.left(), area.right() - frame.width() + 1)));
        frame.moveTop(std::clamp(frame.top(), area.top(),
                                std::max(area.top(), area.bottom() - frame.height() + 1)));
        move(pos() + frame.topLeft() - frameGeometry().topLeft());
        fitPending_ = false;
    }

    void loadImage(bool keepSelection = false)
    {
        cache_.removeIf([this](auto it) { return !inCacheRange(files_.indexOf(it.key())); });
        const auto &path = files_.at(index_);
        if (keepSelection && current_ && cache_.contains(path)) {
            updateTitle(QFileInfo(path));
        } else {
            extra_ = {};
            if (!keepSelection)
                notice_.hide();
            showImage(cache_.value(path));
        }
        preload();
    }

    bool inCacheRange(qsizetype index) const
    {
        return index >= 0 && index < files_.size()
            && index >= index_ - preloadRadius_ && index <= index_ + preloadRadius_;
    }

    void setImage(const LoadedImage &next)
    {
        requestedImage_ = 0;
        if (!next)
            extra_ = {};
        const auto previous = current_.image.cacheKey();
        current_ = next;
        if (current_.image.cacheKey() == previous)
            return;
        quarterTurns_ = 0;
        view_ = {};
        imageDrag_.reset();
        sharpening_ = Sharpening::Off;
        gammaTenths_ = 10;
        adjustedImage_ = {};
        updateImageActions();
    }

    void showImage(const LoadedImage &next)
    {
        const QFileInfo file(files_.at(index_));
        if (isFullScreen() && next.index != current_.index && next.imageCount > 1)
            showNotice(tr("Image %1 of %2").arg(next.index + 1).arg(next.imageCount));
        setImage(next);
        if (!current_.error.isEmpty())
            message_ = tr("Could not open %1\n%2\n\nUse Left / Right to continue.")
                           .arg(file.fileName(), current_.error);
        else if (!current_)
            message_ = tr("Loading %1...").arg(file.fileName());
        else
            message_.clear();
        updateTitle(file);
        fitWindowToImage();
        update();
    }

    void updateTitle(const QFileInfo &file)
    {
        const QString selected = current_.imageCount > 1
            ? tr(" - Image %1").arg(current_.index + 1) : QString();
        const QSize pixels = displaySize();
        const QString resolution = current_
            ? tr(" - %1 \u00d7 %2").arg(pixels.width()).arg(pixels.height()) : QString();
        setWindowTitle(tr("%1 (%2/%3)%4%5 - Image Viewer %6")
                           .arg(file.absoluteDir().dirName() + QLatin1Char('/') + file.fileName())
                           .arg(index_ + 1).arg(files_.size()).arg(selected).arg(resolution)
                           .arg(QCoreApplication::applicationVersion()));
    }

    void acceptDecode(const QString &path, const FileStamp &stamp, const LoadedImage &result)
    {
        const qsizetype index = files_.indexOf(path);
        if (!inCacheRange(index) || stamps_.value(path) != stamp)
            return;
        if (!result.index) {
            cache_.insert(path, result);
        } else {
            // A newer key press or file change supersedes this request.
            if (index != index_ || result.index != requestedImage_)
                return;
            if (!result) {
                requestedImage_ = 0;
                showNotice(tr("Could not open image %1").arg(result.index + 1));
                return;
            }
            extra_ = result;
        }
        if (index == index_)
            showImage(result);
    }

    void preload()
    {
        // Bound concurrent decodes. Recompute priorities after each result
        // so rapid navigation never leaves a long queue of obsolete work.
        auto schedule = [this](qsizetype candidateIndex) {
            if (pending_.size() >= maxPendingDecodes_ || !inCacheRange(candidateIndex))
                return;
            const QString path = files_.at(candidateIndex);
            const int imageIndex = candidateIndex == index_ ? requestedImage_ : 0;
            if (pending_.contains(path) || (!imageIndex && cache_.contains(path)))
                return;
            pending_.insert(path);
            const FileStamp stamp = stamps_.value(path);
            workers_.start([this, path, stamp, imageIndex] {
                auto result = loadImageFile(path, imageIndex);
                QMetaObject::invokeMethod(this, [this, path, stamp, result = std::move(result)] {
                    pending_.remove(path);
                    acceptDecode(path, stamp, result);
                    preload();
                }, Qt::QueuedConnection);
            });
        };
        schedule(index_);
        for (qsizetype distance = 1;
             distance <= preloadRadius_ && pending_.size() < maxPendingDecodes_; ++distance) {
            schedule(index_ + distance);
            schedule(index_ - distance);
        }
    }

    static constexpr qsizetype preloadRadius_ = 5;
    static constexpr qsizetype maxPendingDecodes_ = 7;

    FullscreenCloseButton closeButton_{this};
    QAction *copyAction_ = addAction(tr("Copy image"), this, &ImageViewer::copyImage);
    QAction *saveAction_ = addAction(tr("Save As..."), this, &ImageViewer::saveAs);
    QAction *rotateRightAction_ = addAction(tr("Rotate clockwise"), this, [this] { rotate(1); });
    QAction *rotateLeftAction_ = addAction(tr("Rotate counterclockwise"), this, [this] { rotate(-1); });
    QLabel notice_{this};
    QTimer noticeTimer_;
    bool saving_ = false;
    std::optional<QPoint> windowDragStart_;
    std::optional<ImageDrag> imageDrag_;
    qint64 wheelRemainder_ = 0;
    ImageView view_;
    int quarterTurns_ = 0;
    Qt::WindowStates windowedState_ = Qt::WindowNoState;
    QRect windowedGeometry_;
    bool fitPending_ = true;

    QString directory_;
    QStringList files_;
    qsizetype index_ = -1;
    int requestedImage_ = 0;
    LoadedImage current_;
    LoadedImage extra_; // Only the most recently viewed extra image of this file.
    QImage adjustedImage_;
    Sharpening sharpening_ = Sharpening::Off;
    int gammaTenths_ = 10;
    QString message_;
    QFileSystemWatcher watcher_;
    QTimer refreshTimer_;
    QMap<QString, FileStamp> stamps_;
    QMap<QString, LoadedImage> cache_;
    QSet<QString> pending_;
    QThreadPool workers_;
};

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationVersion(QStringLiteral(IMAGE_VIEWER_VERSION));
    app.setWindowIcon(QIcon(QStringLiteral(":/iv/image-viewer.png")));
    app.setDesktopFileName(QStringLiteral("image-viewer"));
    // JPEG 2000 needs substantial temporary memory beyond the decoded pixels.
    // Keep a bounded budget; QT_IMAGEIO_MAXALLOC can override it at runtime.
    QImageReader::setAllocationLimit(1024);
    ImageViewer viewer(app.arguments());
    viewer.show();
    viewer.move(viewer.pos() + viewer.screen()->availableGeometry().center()
                - viewer.frameGeometry().center());
    return app.exec();
}
