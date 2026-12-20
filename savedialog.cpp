// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#include "savedialog.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("SaveAs", text);
}

bool chooseJpegSettings(QWidget *parent, const SaveSource &source, SaveOptions &options)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Save as JPEG"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *controls = new QWidget;
    QRadioButton *optimize = nullptr;
    if (source.isJpeg()) {
        auto *notice = new QLabel(tr("Only the displayed image is saved. Other images, thumbnails "
                                     "and attached videos are omitted."));
        notice->setWordWrap(true);
        layout->addWidget(notice);
        optimize = new QRadioButton(source.quarterTurns ? tr("Rotate &without quality loss")
                                                       : tr("&Optimize without quality loss"));
        QObject::connect(optimize, &QRadioButton::toggled, controls, &QWidget::setDisabled);
        optimize->setChecked(true);
        layout->addWidget(optimize);
        auto *hint = new QLabel(source.quarterTurns
            ? tr("If rotation would crop the photo, the viewer optimizes the JPEG when possible "
                 "and uses EXIF orientation. Some apps ignore this setting.")
            : tr("Keeps the original pixels, EXIF orientation and color profile."));
        hint->setWordWrap(true);
        hint->setIndent(20);
        layout->addWidget(hint);
        layout->addSpacing(8);
        layout->addWidget(new QRadioButton(tr("&Re-encode with Jpegli")));
    }

    auto *row = new QHBoxLayout(controls);
    row->setContentsMargins(optimize ? 20 : 0, 0, 0, 0);
    auto *quality = new QSpinBox;
    auto *slider = new QSlider(Qt::Horizontal);
    quality->setRange(1, 100);
    slider->setRange(1, 100);
    slider->setMinimumWidth(170);
    slider->setAccessibleName(tr("JPEG quality"));
    QObject::connect(slider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
    QObject::connect(quality, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    quality->setValue(options.quality);
    auto *label = new QLabel(tr("&Quality"));
    label->setBuddy(quality);
    row->addWidget(label);
    row->addWidget(slider);
    row->addWidget(quality);
    layout->addWidget(controls);
    if (!optimize && source.image.hasAlphaChannel())
        layout->addWidget(new QLabel(tr("Transparent areas will be filled with white.")));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    options.optimizeJpeg = optimize && optimize->isChecked();
    options.quality = quality->value();
    return true;
}

} // namespace

std::optional<SaveOptions> chooseSaveOptions(QWidget *parent, const SaveSource &source)
{
    const QString jpeg = tr("JPEG image (*.jpg *.jpeg)");
    const QString png = tr("PNG image (*.png)");
    const QString filters = jpeg + ";;" + png;
    QString selected = source.isJpeg() ? jpeg : png;
    const auto suffix = [&] { return selected == jpeg ? ".jpg" : ".png"; };
    const QFileInfo input(source.path);
    QString path = input.dir().filePath(input.completeBaseName() + tr("-copy") + suffix());
    for (;;) {
        path = QFileDialog::getSaveFileName(parent, tr("Save As"), path, filters, &selected);
        if (path.isEmpty())
            return std::nullopt;
        // An explicit extension determines the actual encoding. Some platforms
        // leave extensionless names unchanged, even with a filter selected.
        if (QFileInfo(path).suffix().isEmpty()) {
            if (path.endsWith('.'))
                path.chop(1);
            path += suffix();
            // The native overwrite prompt only covered the path it returned.
            if (QFileInfo::exists(path)
                && QMessageBox::question(parent, tr("Save As"),
                       tr("Replace the existing file %1?").arg(QDir::toNativeSeparators(path)),
                       QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                continue;
        }
        SaveOptions options{path};
        const auto format = options.format();
        if (format.isEmpty()) {
            QMessageBox::warning(parent, tr("Save As"), tr("Choose a .jpg, .jpeg or .png filename."));
            continue;
        }
        if (format == "jpeg" && !chooseJpegSettings(parent, source, options))
            return std::nullopt;
        return options;
    }
}
