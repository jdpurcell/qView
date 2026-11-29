#ifndef QVSHORTCUTDIALOG_H
#define QVSHORTCUTDIALOG_H

#include <QDialog>
#include <QAbstractButton>
#include <functional>
#include "shortcutmanager.h"

namespace Ui {
class QVShortcutDialog;
}

class QVShortcutDialog : public QDialog
{
    Q_OBJECT

public:
    using FindConflict = std::function<QString(const QKeySequence &)>;

    explicit QVShortcutDialog(
        const QStringList &shortcuts,
        const QStringList *defaultShortcuts,
        FindConflict findConflict,
        QWidget *parent = nullptr
    );
    ~QVShortcutDialog() override;

signals:
    void shortcutsListChanged(const QStringList &shortcuts);

private slots:
    void buttonBoxClicked(QAbstractButton *button);

private:
    void done(int r) override;

    Ui::QVShortcutDialog *ui;

    QStringList defaultShortcuts;
    FindConflict findConflict;
};

#endif // QVSHORTCUTDIALOG_H
