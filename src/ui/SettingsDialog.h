#pragma once

#include "core/ConsoleTypes.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QSpinBox>
#include <QString>
#include <QVector>
#include <cstdint>

namespace hakchi::ui {

struct AppSettings {
    core::ConsoleType targetConsole = core::ConsoleType::Unknown;
    int maxGamesPerFolder = 30;
    bool autoPatchOnImport = true;
    bool compressRomsOnImport = true;
    bool compressBoxArtPngs = false;
    bool centerBoxArtThumbnails = false;
    bool showAllCores = false;
    bool alwaysShowCommandLine = false;
    bool checkKernelUpdates = true;
    // 0 = Show all, 1 = Hide Canoe, 2 = Hide Kachikachi, 3 = Hide both
    int usbBuiltInNoteMode = 0;

    static AppSettings load();
    void save() const;
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const AppSettings& current,
                            bool consoleOnline,
                            core::ConsoleType detectedConsole,
                            const QMap<QString, QString>& consoleConfig,
                            QWidget* parent = nullptr);

    AppSettings settings() const;
    void updateDetectedTarget(core::ConsoleType detected);
    bool consoleConfigModified() const { return consoleOnline_; }
    QMap<QString, QString> consoleConfig() const;

    // 1:1 with Hakchi2-CE SelectSnesButtonsForm.cs bitmask
    static uint16_t parseResetCombo(const QString& hexStr);
    static QString formatResetCombo(uint16_t mask);
    static QString describeResetCombo(uint16_t mask);

signals:
    void checkKernelUpdatesRequested();

private slots:
    void onAcceptClicked();
    void updateComboSummary();

private:
    uint16_t currentResetComboMask() const;

    bool consoleOnline_ = false;
    QMap<QString, QString> initialConsoleConfig_;

    // Library tab
    QComboBox* targetConsoleCombo_ = nullptr;
    QSpinBox* maxGamesSpin_ = nullptr;
    QCheckBox* autoPatchCheck_ = nullptr;
    QCheckBox* compressRomsCheck_ = nullptr;
    QCheckBox* compressBoxArtCheck_ = nullptr;
    QCheckBox* centerBoxArtCheck_ = nullptr;
    QCheckBox* showAllCoresCheck_ = nullptr;
    QCheckBox* alwaysShowCommandLineCheck_ = nullptr;
    QCheckBox* checkKernelUpdatesCheck_ = nullptr;
    QComboBox* usbBuiltInNoteCombo_ = nullptr;

    // Console tab (p0000_config)
    QCheckBox* resetHackCheck_ = nullptr;
    QWidget* resetComboGrid_ = nullptr;
    QLabel* resetComboSummary_ = nullptr;
    QVector<QPair<uint16_t, QCheckBox*>> buttonChecks_;
    QCheckBox* disableArmetCheck_ = nullptr;
    QCheckBox* autofireCheck_ = nullptr;
    QCheckBox* autofireXyCheck_ = nullptr;
    QSpinBox* autofireIntervalSpin_ = nullptr;
    QCheckBox* fcStartCheck_ = nullptr;
    QLineEdit* snesArgsEdit_ = nullptr;
    QLineEdit* nesArgsEdit_ = nullptr;
    QLineEdit* retroarchArgsEdit_ = nullptr;
};

} // namespace hakchi::ui
