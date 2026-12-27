#include "ui/GameGenieDialog.h"
#include "games/GameGenie.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QVBoxLayout>

namespace hakchi::ui {

GameGenieDialog::GameGenieDialog(const QString& gameName,
                                 const QString& gameCode,
                                 const QString& gameDir,
                                 QWidget* parent)
    : QDialog(parent),
      gameDir_(gameDir) {
    setWindowTitle(QStringLiteral("Game Genie — %1").arg(gameName));
    resize(480, 380);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    auto* addRow = new QHBoxLayout();
    addRow->setSpacing(6);
    codeInput_ = new QLineEdit(this);
    codeInput_->setPlaceholderText(QStringLiteral("SNES (XXXX-XXXX) or NES (6/8 letters)"));
    connect(codeInput_, &QLineEdit::returnPressed, this, &GameGenieDialog::onAddCode);

    auto* addBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add-symbolic")),
                                   QStringLiteral("Add"), this);
    addBtn->setAutoDefault(false);
    connect(addBtn, &QPushButton::clicked, this, &GameGenieDialog::onAddCode);
    addRow->addWidget(codeInput_, 1);
    addRow->addWidget(addBtn);
    root->addLayout(addRow);

    codesList_ = new QListWidget(this);
    codesList_->setSelectionMode(QAbstractItemView::ExtendedSelection);

    const QStringList existingList = games::GameGenie::loadCodesFile(gameDir_);
    const QSet<QString> existingSet(existingList.begin(), existingList.end());
    QSet<QString> addedCodes;

    // Populate matching built-in GameGenieDB.xml cheats (pre-checked if already in gamegenie.txt)
    for (const auto& dbEntry : games::GameGenie::lookupDatabase(gameCode)) {
        const QString rawCode = dbEntry.code.toUpper().trimmed();
        if (rawCode.isEmpty() || addedCodes.contains(rawCode)) continue;
        addedCodes.insert(rawCode);
        const QString label = dbEntry.description.isEmpty()
            ? rawCode
            : QStringLiteral("%1 — %2").arg(rawCode, dbEntry.description);
        auto* item = new QListWidgetItem(label, codesList_);
        item->setData(Qt::UserRole, rawCode);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(existingSet.contains(rawCode) ? Qt::Checked : Qt::Unchecked);
    }

    // Append any custom codes already saved in gamegenie.txt that weren't in the DB
    for (const QString& c : existingList) {
        const QString rawCode = c.toUpper().trimmed();
        if (rawCode.isEmpty() || addedCodes.contains(rawCode)) continue;
        addedCodes.insert(rawCode);
        auto* item = new QListWidgetItem(rawCode, codesList_);
        item->setData(Qt::UserRole, rawCode);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    auto* delShortcut = new QShortcut(QKeySequence::Delete, codesList_);
    delShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(delShortcut, &QShortcut::activated, this, &GameGenieDialog::onRemoveSelected);
    root->addWidget(codesList_, 1);

    auto* footer = new QHBoxLayout();
    auto* removeBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic")),
                                      QStringLiteral("Remove"), this);
    removeBtn->setAutoDefault(false);
    connect(removeBtn, &QPushButton::clicked, this, &GameGenieDialog::onRemoveSelected);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
    if (auto* applyBtn = buttonBox->button(QDialogButtonBox::Apply)) {
        applyBtn->setText(QStringLiteral("Apply to ROM"));
        applyBtn->setDefault(false);
        applyBtn->setAutoDefault(false);
        connect(applyBtn, &QPushButton::clicked, this, &GameGenieDialog::onApplyAndClose);
    }
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(removeBtn);
    footer->addStretch();
    footer->addWidget(buttonBox);
    root->addLayout(footer);
}

void GameGenieDialog::onAddCode() {
    const QString code = codeInput_->text().toUpper().trimmed();
    if (code.isEmpty()) return;
    auto* item = new QListWidgetItem(code, codesList_);
    item->setData(Qt::UserRole, code);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Checked);
    codeInput_->clear();
}

void GameGenieDialog::onRemoveSelected() {
    qDeleteAll(codesList_->selectedItems());
}

void GameGenieDialog::onApplyAndClose() {
    QStringList checkedCodes;
    for (int i = 0; i < codesList_->count(); ++i) {
        auto* item = codesList_->item(i);
        if (item->checkState() == Qt::Checked) {
            const QString raw = item->data(Qt::UserRole).toString().trimmed();
            checkedCodes.append(raw.isEmpty() ? item->text().trimmed() : raw);
        }
    }

    if (checkedCodes.isEmpty()) {
        games::GameGenie::saveCodesFile(gameDir_, {});
        accept();
        return;
    }

    QString err;
    if (!games::GameGenie::applyCodesToGameDir(gameDir_, checkedCodes, &err)) {
        QMessageBox::warning(this, QStringLiteral("Game Genie"), err);
        return;
    }
    accept();
}

} // namespace hakchi::ui
