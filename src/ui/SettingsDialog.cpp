#include "ui/SettingsDialog.h"
#include "core/TargetConsole.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QVBoxLayout>

namespace hakchi::ui {

AppSettings AppSettings::load() {
    QSettings qs;
    AppSettings s;
    s.targetConsole = core::loadTargetConsole(qs);
    s.maxGamesPerFolder = qs.value(QStringLiteral("sync/maxGamesPerFolder"), 30).toInt();
    s.autoPatchOnImport = qs.value(QStringLiteral("import/autoPatch"), true).toBool();
    s.compressRomsOnImport = qs.value(QStringLiteral("import/compressRoms"), true).toBool();
    s.compressBoxArtPngs = qs.value(QStringLiteral("import/compressBoxArt"), false).toBool();
    s.centerBoxArtThumbnails = qs.value(QStringLiteral("import/centerBoxArt"), false).toBool();
    s.showAllCores = qs.value(QStringLiteral("library/showAllCores"), false).toBool();
    s.alwaysShowCommandLine = qs.value(QStringLiteral("library/alwaysShowCommandLine"), false).toBool();
    s.checkKernelUpdates = qs.value(QStringLiteral("updates/checkKernelPackage"), true).toBool();
    s.usbBuiltInNoteMode = qs.value(QStringLiteral("usb/builtInNoteMode"), 0).toInt();
    if (s.usbBuiltInNoteMode < 0 || s.usbBuiltInNoteMode > 3) s.usbBuiltInNoteMode = 0;
    return s;
}

void AppSettings::save() const {
    QSettings qs;
    core::saveTargetConsole(qs, targetConsole);
    qs.setValue(QStringLiteral("sync/maxGamesPerFolder"), maxGamesPerFolder);
    qs.setValue(QStringLiteral("import/autoPatch"), autoPatchOnImport);
    qs.setValue(QStringLiteral("import/compressRoms"), compressRomsOnImport);
    qs.setValue(QStringLiteral("import/compressBoxArt"), compressBoxArtPngs);
    qs.setValue(QStringLiteral("import/centerBoxArt"), centerBoxArtThumbnails);
    qs.setValue(QStringLiteral("library/showAllCores"), showAllCores);
    qs.setValue(QStringLiteral("library/alwaysShowCommandLine"), alwaysShowCommandLine);
    qs.setValue(QStringLiteral("updates/checkKernelPackage"), checkKernelUpdates);
    qs.setValue(QStringLiteral("usb/builtInNoteMode"), usbBuiltInNoteMode);
}

SettingsDialog::SettingsDialog(const AppSettings& current,
                               bool consoleOnline,
                               core::ConsoleType detectedConsole,
                               const QMap<QString, QString>& consoleConfig,
                               QWidget* parent)
    : QDialog(parent),
      consoleOnline_(consoleOnline),
      initialConsoleConfig_(consoleConfig) {
    setWindowTitle(QStringLiteral("Configure CloverKit"));
    setMinimumWidth(520);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    auto* tabs = new QTabWidget(this);

    // Tab 1: Library
    auto* libTab = new QWidget(tabs);
    auto* libForm = new QFormLayout(libTab);
    libForm->setContentsMargins(16, 14, 16, 14);
    libForm->setHorizontalSpacing(16);
    libForm->setVerticalSpacing(10);
    libForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    targetConsoleCombo_ = new QComboBox(libTab);
    targetConsoleCombo_->setObjectName(QStringLiteral("targetConsole"));
    if (current.targetConsole == core::ConsoleType::Unknown) {
        targetConsoleCombo_->addItem(QStringLiteral("Not set"), static_cast<int>(core::ConsoleType::Unknown));
    }
    for (core::ConsoleType c : core::selectableTargetConsoles()) {
        targetConsoleCombo_->addItem(core::consoleTypeDisplayName(c), static_cast<int>(c));
    }
    const int targetIdx = targetConsoleCombo_->findData(static_cast<int>(current.targetConsole));
    targetConsoleCombo_->setCurrentIndex(targetIdx >= 0 ? targetIdx : 0);

    if (consoleOnline_) updateDetectedTarget(detectedConsole);

    maxGamesSpin_ = new QSpinBox(libTab);
    maxGamesSpin_->setRange(0, 100);
    maxGamesSpin_->setSpecialValueText(QStringLiteral("No folder splitting"));
    maxGamesSpin_->setValue(current.maxGamesPerFolder);

    autoPatchCheck_ = new QCheckBox(QStringLiteral("Apply compatibility patches on import"), libTab);
    autoPatchCheck_->setChecked(current.autoPatchOnImport);

    compressRomsCheck_ = new QCheckBox(QStringLiteral("Auto-compress ROMs on import (.7z)"), libTab);
    compressRomsCheck_->setChecked(current.compressRomsOnImport);

    compressBoxArtCheck_ = new QCheckBox(QStringLiteral("Compress box art PNGs"), libTab);
    compressBoxArtCheck_->setChecked(current.compressBoxArtPngs);
    compressBoxArtCheck_->setToolTip(
        QStringLiteral("Converts cover art to 256-color indexed PNGs to save space (may cause slight dithering on gradients)."));

    centerBoxArtCheck_ = new QCheckBox(QStringLiteral("Center box art thumbnails"), libTab);
    centerBoxArtCheck_->setChecked(current.centerBoxArtThumbnails);
    centerBoxArtCheck_->setToolTip(
        QStringLiteral("Pads non-square cover art with transparent borders to fixed 228x204 and 40x40 dimensions."));

    showAllCoresCheck_ = new QCheckBox(
        QStringLiteral("Show all cores in core selection regardless of platform"), libTab);
    showAllCoresCheck_->setChecked(current.showAllCores);

    alwaysShowCommandLineCheck_ = new QCheckBox(
        QStringLiteral("Always show command line field"), libTab);
    alwaysShowCommandLineCheck_->setChecked(current.alwaysShowCommandLine);

    auto* updateCheckRow = new QHBoxLayout();
    updateCheckRow->setContentsMargins(0, 0, 0, 0);
    updateCheckRow->setSpacing(8);
    checkKernelUpdatesCheck_ = new QCheckBox(
        QStringLiteral("Check for kernel package updates before install or repair"), libTab);
    checkKernelUpdatesCheck_->setChecked(current.checkKernelUpdates);
    auto* checkNowBtn = new QPushButton(
        QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                         QIcon::fromTheme(QStringLiteral("view-refresh"))),
        QStringLiteral("Check Now"), libTab);
    checkNowBtn->setAutoDefault(false);
    connect(checkNowBtn, &QPushButton::clicked, this, &SettingsDialog::checkKernelUpdatesRequested);
    updateCheckRow->addWidget(checkKernelUpdatesCheck_);
    updateCheckRow->addStretch(1);
    updateCheckRow->addWidget(checkNowBtn);

    usbBuiltInNoteCombo_ = new QComboBox(libTab);
    usbBuiltInNoteCombo_->addItem(QStringLiteral("Show all"), 0);
    usbBuiltInNoteCombo_->addItem(QStringLiteral("Hide Canoe"), 1);
    usbBuiltInNoteCombo_->addItem(QStringLiteral("Hide Kachikachi"), 2);
    usbBuiltInNoteCombo_->addItem(QStringLiteral("Hide both"), 3);
    const int noteIdx = usbBuiltInNoteCombo_->findData(current.usbBuiltInNoteMode);
    usbBuiltInNoteCombo_->setCurrentIndex(noteIdx >= 0 ? noteIdx : 0);

    libForm->addRow(QStringLiteral("Target console:"), targetConsoleCombo_);
    libForm->addRow(QStringLiteral("Max games per folder:"), maxGamesSpin_);
    libForm->addRow(QStringLiteral("Built-in emulator notes in USB Drive Manager:"), usbBuiltInNoteCombo_);
    libForm->addRow(QString(), autoPatchCheck_);
    libForm->addRow(QString(), compressRomsCheck_);
    libForm->addRow(QString(), compressBoxArtCheck_);
    libForm->addRow(QString(), centerBoxArtCheck_);
    libForm->addRow(QString(), showAllCoresCheck_);
    libForm->addRow(QString(), alwaysShowCommandLineCheck_);
    libForm->addRow(QString(), updateCheckRow);
    tabs->addTab(libTab,
                 QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                  QIcon::fromTheme(QStringLiteral("configure"))),
                 QStringLiteral("General"));

    // Tab 2: Console (p0000_config)
    auto* consoleTab = new QWidget(tabs);
    auto* consoleLayout = new QVBoxLayout(consoleTab);
    consoleLayout->setContentsMargins(16, 14, 16, 14);
    consoleLayout->setSpacing(10);

    if (!consoleOnline_) {
        auto* offlineLbl = new QLabel(QStringLiteral("Connect a console to edit console settings."), consoleTab);
        offlineLbl->setEnabled(false);
        consoleLayout->addWidget(offlineLbl);
    }

    auto* cForm = new QFormLayout();
    cForm->setHorizontalSpacing(16);
    cForm->setVerticalSpacing(8);
    cForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    const QString homeCombo = consoleConfig.value(QStringLiteral("clovercon_home_combination"), QStringLiteral("0x0024"));
    const bool resetEnabled = (homeCombo.compare(QStringLiteral("0x7FFF"), Qt::CaseInsensitive) != 0);
    const uint16_t initialMask = resetEnabled ? parseResetCombo(homeCombo) : 0x0024u;

    resetHackCheck_ = new QCheckBox(QStringLiteral("Controller shortcut to return to menu"), consoleTab);
    resetHackCheck_->setChecked(resetEnabled);

    resetComboGrid_ = new QWidget(consoleTab);
    auto* grid = new QGridLayout(resetComboGrid_);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(4);

    // Exact bitmask from Hakchi2-CE SelectSnesButtonsForm.cs
    struct BtnDef { const char* label; uint16_t bit; int row; int col; };
    const BtnDef defs[] = {
        {"L",      0x0400, 0, 0}, {"R",      0x0800, 0, 1}, {"Up",    0x0010, 0, 2}, {"Down",  0x0020, 0, 3},
        {"Left",   0x0040, 1, 0}, {"Right",  0x0080, 1, 1}, {"Select",0x0004, 1, 2}, {"Start", 0x0008, 1, 3},
        {"Y",      0x0200, 2, 0}, {"X",      0x0100, 2, 1}, {"B",     0x0002, 2, 2}, {"A",     0x0001, 2, 3},
    };
    for (const auto& d : defs) {
        auto* cb = new QCheckBox(QString::fromLatin1(d.label), resetComboGrid_);
        cb->setChecked((initialMask & d.bit) != 0);
        connect(cb, &QCheckBox::toggled, this, &SettingsDialog::updateComboSummary);
        grid->addWidget(cb, d.row, d.col);
        buttonChecks_.push_back({d.bit, cb});
    }
    resetComboSummary_ = new QLabel(resetComboGrid_);
    resetComboSummary_->setEnabled(false);
    grid->addWidget(resetComboSummary_, 3, 0, 1, 4);
    resetComboGrid_->setEnabled(resetEnabled);
    connect(resetHackCheck_, &QCheckBox::toggled, resetComboGrid_, &QWidget::setEnabled);
    updateComboSummary();

    disableArmetCheck_ = new QCheckBox(QStringLiteral("Disable epilepsy protection"), consoleTab);
    disableArmetCheck_->setChecked(consoleConfig.value(QStringLiteral("disable_armet")) == QStringLiteral("y"));

    autofireCheck_ = new QCheckBox(QStringLiteral("Enable controller autofire"), consoleTab);
    autofireCheck_->setChecked(consoleConfig.value(QStringLiteral("clovercon_autofire")) == QStringLiteral("1"));

    autofireXyCheck_ = new QCheckBox(QStringLiteral("Autofire on X/Y buttons"), consoleTab);
    autofireXyCheck_->setChecked(consoleConfig.value(QStringLiteral("clovercon_autofire_xy")) == QStringLiteral("1"));

    autofireIntervalSpin_ = new QSpinBox(consoleTab);
    autofireIntervalSpin_->setRange(1, 60);
    bool okInterval = false;
    const int intervalVal = consoleConfig.value(QStringLiteral("clovercon_autofire_interval")).toInt(&okInterval);
    autofireIntervalSpin_->setValue(okInterval ? std::clamp(intervalVal, 1, 60) : 8);
    autofireIntervalSpin_->setEnabled(autofireCheck_->isChecked());
    connect(autofireCheck_, &QCheckBox::toggled, autofireIntervalSpin_, &QWidget::setEnabled);

    fcStartCheck_ = new QCheckBox(QStringLiteral("Use Up + A + B on Controller 2 as Start (Famicom)"), consoleTab);
    fcStartCheck_->setChecked(consoleConfig.value(QStringLiteral("clovercon_fc_start")) == QStringLiteral("1"));

    snesArgsEdit_ = new QLineEdit(consoleConfig.value(QStringLiteral("snes_extra_args")), consoleTab);
    nesArgsEdit_ = new QLineEdit(consoleConfig.value(QStringLiteral("nes_extra_args")), consoleTab);
    retroarchArgsEdit_ = new QLineEdit(consoleConfig.value(QStringLiteral("retroarch_extra_args")), consoleTab);

    cForm->addRow(QString(), resetHackCheck_);
    cForm->addRow(QStringLiteral("Reset shortcut:"), resetComboGrid_);
    cForm->addRow(QString(), disableArmetCheck_);
    cForm->addRow(QString(), autofireCheck_);
    cForm->addRow(QString(), autofireXyCheck_);
    cForm->addRow(QStringLiteral("Autofire interval (frames):"), autofireIntervalSpin_);
    cForm->addRow(QString(), fcStartCheck_);
    cForm->addRow(QStringLiteral("SNES extra args:"), snesArgsEdit_);
    cForm->addRow(QStringLiteral("NES extra args:"), nesArgsEdit_);
    cForm->addRow(QStringLiteral("RetroArch extra args:"), retroarchArgsEdit_);

    auto* cFormHolder = new QWidget(consoleTab);
    cFormHolder->setLayout(cForm);
    cFormHolder->setEnabled(consoleOnline_);
    consoleLayout->addWidget(cFormHolder);
    consoleLayout->addStretch(1);

    tabs->addTab(consoleTab, QIcon::fromTheme(QStringLiteral("computer-symbolic")), QStringLiteral("Console"));
    root->addWidget(tabs, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::onAcceptClicked);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

uint16_t SettingsDialog::parseResetCombo(const QString& hexStr) {
    QString s = hexStr.trimmed();
    if (s.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
        s = s.mid(2);
    }
    bool ok = false;
    const uint16_t val = s.toUShort(&ok, 16);
    return ok ? static_cast<uint16_t>(val & 0x0FFFu) : 0x0024u;
}

QString SettingsDialog::formatResetCombo(uint16_t mask) {
    return QStringLiteral("0x%1").arg(mask & 0x0FFFu, 4, 16, QLatin1Char('0')).toUpper();
}

QString SettingsDialog::describeResetCombo(uint16_t mask) {
    struct NameBit { uint16_t bit; const char* name; };
    const NameBit order[] = {
        {0x0400, "L"}, {0x0800, "R"}, {0x0010, "Up"}, {0x0020, "Down"},
        {0x0040, "Left"}, {0x0080, "Right"}, {0x0004, "Select"}, {0x0008, "Start"},
        {0x0200, "Y"}, {0x0100, "X"}, {0x0002, "B"}, {0x0001, "A"},
    };
    QStringList parts;
    for (const auto& nb : order) {
        if ((mask & nb.bit) != 0) parts.append(QString::fromLatin1(nb.name));
    }
    return parts.isEmpty() ? QStringLiteral("None") : parts.join(QStringLiteral(" + "));
}

uint16_t SettingsDialog::currentResetComboMask() const {
    uint16_t mask = 0;
    for (const auto& pair : buttonChecks_) {
        if (pair.second->isChecked()) {
            mask |= pair.first;
        }
    }
    return mask;
}

void SettingsDialog::updateComboSummary() {
    const uint16_t mask = currentResetComboMask();
    resetComboSummary_->setText(QStringLiteral("%1 (%2)").arg(describeResetCombo(mask), formatResetCombo(mask)));
}

void SettingsDialog::onAcceptClicked() {
    if (consoleOnline_ && resetHackCheck_->isChecked()) {
        int count = 0;
        const uint16_t mask = currentResetComboMask();
        for (int i = 0; i < 12; ++i) {
            if ((mask & (1u << i)) != 0) ++count;
        }
        if (count < 2) {
            QMessageBox::warning(this, QStringLiteral("Reset Shortcut"),
                                 QStringLiteral("Select at least 2 buttons for the reset shortcut."));
            return;
        }
    }
    accept();
}

void SettingsDialog::updateDetectedTarget(core::ConsoleType detected) {
    // Disconnect unlocks the last detected selection, even if this dialog opened offline.
    const int index = targetConsoleCombo_->findData(static_cast<int>(detected));
    const bool known = core::isTargetConsole(detected) && index >= 0;
    if (known) {
        targetConsoleCombo_->setCurrentIndex(index);
    }
    targetConsoleCombo_->setEnabled(!known);
    targetConsoleCombo_->setToolTip(known ? QStringLiteral("Disconnect the console to change the target.") : QString());
}

AppSettings SettingsDialog::settings() const {
    AppSettings s;
    s.targetConsole = static_cast<core::ConsoleType>(targetConsoleCombo_->currentData().toInt());
    s.maxGamesPerFolder = maxGamesSpin_->value();
    s.autoPatchOnImport = autoPatchCheck_->isChecked();
    s.compressRomsOnImport = compressRomsCheck_->isChecked();
    s.compressBoxArtPngs = compressBoxArtCheck_->isChecked();
    s.centerBoxArtThumbnails = centerBoxArtCheck_->isChecked();
    s.showAllCores = showAllCoresCheck_->isChecked();
    s.alwaysShowCommandLine = alwaysShowCommandLineCheck_->isChecked();
    s.checkKernelUpdates = checkKernelUpdatesCheck_->isChecked();
    s.usbBuiltInNoteMode = usbBuiltInNoteCombo_->currentData().toInt();
    return s;
}

QMap<QString, QString> SettingsDialog::consoleConfig() const {
    QMap<QString, QString> cfg = initialConsoleConfig_;
    cfg[QStringLiteral("clovercon_home_combination")] =
        resetHackCheck_->isChecked() ? formatResetCombo(currentResetComboMask()) : QStringLiteral("0x7FFF");
    cfg[QStringLiteral("disable_armet")] = disableArmetCheck_->isChecked() ? QStringLiteral("y") : QStringLiteral("n");
    cfg[QStringLiteral("clovercon_autofire")] = autofireCheck_->isChecked() ? QStringLiteral("1") : QStringLiteral("0");
    cfg[QStringLiteral("clovercon_autofire_xy")] = autofireXyCheck_->isChecked() ? QStringLiteral("1") : QStringLiteral("0");
    cfg[QStringLiteral("clovercon_autofire_interval")] = QString::number(autofireIntervalSpin_->value());
    cfg[QStringLiteral("clovercon_fc_start")] = fcStartCheck_->isChecked() ? QStringLiteral("1") : QStringLiteral("0");
    cfg[QStringLiteral("snes_extra_args")] = snesArgsEdit_->text().trimmed();
    cfg[QStringLiteral("nes_extra_args")] = nesArgsEdit_->text().trimmed();
    cfg[QStringLiteral("retroarch_extra_args")] = retroarchArgsEdit_->text().trimmed();
    return cfg;
}

} // namespace hakchi::ui
