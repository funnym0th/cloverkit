#pragma once

#include <QDialog>

namespace hakchi::ui {

class AboutDialog : public QDialog {
    Q_OBJECT

public:
    explicit AboutDialog(QWidget* parent = nullptr);
};

} // namespace hakchi::ui
