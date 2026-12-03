#ifndef SIMPSCRIPT_H
#define SIMPSCRIPT_H

#include <QStringList>
#include <QVariant>

#include <functional>

namespace SimpScript
{
constexpr qsizetype maxSourceLength = 1024 * 1024;

// Host callbacks exchange scalar QVariants. An invalid variant represents
// null. Set error to report a script diagnostic at the call site.
struct HostFunction
{
    QString name;
    QStringList parameters;
    std::function<QVariant(const QVariantList &, QString &error)> invoke;
    bool returnsValue = false;
};

bool isKeyword(const QString &word);

// Validate the complete script before running it. Returns an empty string on
// success, or the first diagnostic with its physical source location.
QString run(const QString &source, const QList<HostFunction> &hostFunctions);
}

#endif // SIMPSCRIPT_H
