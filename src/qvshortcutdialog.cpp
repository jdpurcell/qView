#include "qvshortcutdialog.h"
#include "ui_qvshortcutdialog.h"

#include <QMessageBox>
#include <QPushButton>

QVShortcutDialog::QVShortcutDialog(
    const QStringList &shortcuts,
    const QStringList *defaultShortcuts,
    FindConflict findConflict,
    QWidget *parent
) :
    QDialog(parent),
    ui(new Ui::QVShortcutDialog),
    defaultShortcuts(defaultShortcuts ? *defaultShortcuts : QStringList{}),
    findConflict(std::move(findConflict))
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & (~Qt::WindowContextHelpButtonHint | Qt::CustomizeWindowHint));

    connect(ui->buttonBox, &QDialogButtonBox::clicked, this, &QVShortcutDialog::buttonBoxClicked);

    ui->buttonBox->button(QDialogButtonBox::RestoreDefaults)->setVisible(defaultShortcuts != nullptr);
    ui->keySequenceEdit->setKeySequence(shortcuts.join(", "));
    ui->keySequenceEdit->setClearButtonEnabled(true);
}

QVShortcutDialog::~QVShortcutDialog()
{
    delete ui;
}

void QVShortcutDialog::done(int r)
{
    if (r == QDialog::Accepted)
    {
        return;
    }

    QDialog::done(r);
}

void QVShortcutDialog::buttonBoxClicked(QAbstractButton *button)
{
    if (ui->buttonBox->buttonRole(button) == QDialogButtonBox::AcceptRole)
    {
        QStringList shortcutsStringList = ui->keySequenceEdit->keySequence().toString().split(", ");
        shortcutsStringList.removeDuplicates();
        const auto sequenceList = ShortcutManager::stringListToKeySequenceList(shortcutsStringList);

        for (const auto &sequence : sequenceList)
        {
            const auto conflictingShortcut = sequence.isEmpty() ? QString{} : findConflict(sequence);
            if (!conflictingShortcut.isEmpty())
            {
                QString nativeShortcutString = sequence.toString(QKeySequence::NativeText);
                QMessageBox::warning(this, tr("Shortcut Already Used"), tr("\"%1\" is already bound to \"%2\"").arg(nativeShortcutString, conflictingShortcut));
                return;
            }
        }

        emit shortcutsListChanged(shortcutsStringList);
        QDialog::done(QDialog::Accepted);
    }
    else if (ui->buttonBox->buttonRole(button) == QDialogButtonBox::ResetRole)
    {
        ui->keySequenceEdit->setKeySequence(defaultShortcuts.join(", "));
    }
}
