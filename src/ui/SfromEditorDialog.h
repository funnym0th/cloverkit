#pragma once

#include "games/SfromHeader.h"

#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QSpinBox>

namespace hakchi::ui {

class SfromEditorDialog : public QDialog {
    Q_OBJECT

public:
    explicit SfromEditorDialog(const QString& gameName,
                               const games::SfromHeader2Data& initial,
                               QWidget* parent = nullptr);

    games::SfromHeader2Data resultData() const;

private:
    games::SfromHeader2Data data_;
    QLineEdit* presetIdEdit_ = nullptr;
    QLineEdit* extraByteEdit_ = nullptr;
    QSpinBox* volumeSpin_ = nullptr;
    QComboBox* fpsCombo_ = nullptr;
};

} // namespace hakchi::ui
