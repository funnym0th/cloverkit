#include "ui/SfromEditorDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

namespace hakchi::ui {

SfromEditorDialog::SfromEditorDialog(const QString& gameName,
                                     const games::SfromHeader2Data& initial,
                                     QWidget* parent)
    : QDialog(parent),
      data_(initial) {
    setWindowTitle(QStringLiteral("Canoe SFROM Header — %1").arg(gameName));
    setMinimumWidth(340);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);

    auto* form = new QFormLayout();
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    presetIdEdit_ = new QLineEdit(QStringLiteral("%1").arg(initial.presetId, 4, 16, QLatin1Char('0')).toUpper(), this);
    presetIdEdit_->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("^[0-9A-Fa-f]{0,4}$")), this));
    presetIdEdit_->setMaxLength(4);
    form->addRow(QStringLiteral("Preset ID (hex):"), presetIdEdit_);

    extraByteEdit_ = new QLineEdit(QStringLiteral("%1").arg(initial.chip, 2, 16, QLatin1Char('0')).toUpper(), this);
    extraByteEdit_->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("^[0-9A-Fa-f]{0,2}$")), this));
    extraByteEdit_->setMaxLength(2);
    form->addRow(QStringLiteral("Extra byte (hex):"), extraByteEdit_);

    volumeSpin_ = new QSpinBox(this);
    volumeSpin_->setRange(0, 255);
    volumeSpin_->setValue(initial.volume);
    form->addRow(QStringLiteral("Volume (0–255):"), volumeSpin_);

    fpsCombo_ = new QComboBox(this);
    fpsCombo_->addItem(QStringLiteral("60 Hz (NTSC)"), 60);
    fpsCombo_->addItem(QStringLiteral("50 Hz (PAL)"), 50);
    fpsCombo_->setCurrentIndex(initial.fps == 50 ? 1 : 0);
    form->addRow(QStringLiteral("Frame rate:"), fpsCombo_);

    root->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

games::SfromHeader2Data SfromEditorDialog::resultData() const {
    games::SfromHeader2Data out = data_;
    bool ok = false;
    uint16_t preset = presetIdEdit_->text().trimmed().toUShort(&ok, 16);
    if (ok) out.presetId = preset;
    uint8_t extra = static_cast<uint8_t>(extraByteEdit_->text().trimmed().toUShort(&ok, 16));
    if (ok) out.chip = extra;
    out.volume = static_cast<uint8_t>(volumeSpin_->value());
    out.fps = static_cast<uint8_t>(fpsCombo_->currentData().toInt());
    return out;
}

} // namespace hakchi::ui
