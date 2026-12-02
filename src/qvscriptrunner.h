#ifndef QVSCRIPTRUNNER_H
#define QVSCRIPTRUNNER_H

#include <QCoreApplication>

class MainWindow;

class QVScriptRunner
{
    // Preserve the translation context of the command messages moved here.
    Q_DECLARE_TR_FUNCTIONS(MainWindow)

public:
    static void runText(MainWindow &viewer, const QString &source);
    static void runFile(MainWindow &viewer, const QString &path);
};

#endif // QVSCRIPTRUNNER_H
