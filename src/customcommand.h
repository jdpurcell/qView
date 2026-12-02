#ifndef CUSTOMCOMMAND_H
#define CUSTOMCOMMAND_H

#include <QVariant>
#include <QStringList>

struct CustomCommand
{
    QString name;
    QString program;
    QString arguments;
    QStringList shortcuts;
    bool confirm {false};

    static constexpr auto scriptTextProgram = "@ScriptText";
    static constexpr auto scriptFileProgram = "@ScriptFile";
    static constexpr auto scriptFileSuffix = "simp";

    static constexpr auto settingKey = "customcommands";
    static constexpr auto filePathPlaceholder = "%FilePath%";

    static CustomCommand fromVariant(const QVariant &value)
    {
        const auto fields = value.toMap();
        return {
            fields.value("name").toString(),
            fields.value("program").toString(),
            fields.value("arguments").toString(),
            fields.value("shortcuts").toStringList(),
            fields.value("confirm").toBool()
        };
    }

    QVariant toVariant() const
    {
        return QVariantMap{
            {"name", name},
            {"program", program},
            {"arguments", arguments},
            {"shortcuts", shortcuts},
            {"confirm", confirm}
        };
    }
};

#endif // CUSTOMCOMMAND_H
