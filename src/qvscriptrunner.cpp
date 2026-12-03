#include "qvscriptrunner.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "settingsmanager.h"
#include "simpscript.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QStringDecoder>
#else
#include <QTextCodec>
#endif

#include <cmath>
#include <limits>

namespace
{
const SettingsManager::SSetting *findScriptSetting(const SettingsManager &manager, const QString &key, QString &error)
{
    const auto &settingsLibrary = manager.getSettings();
    const auto entry = settingsLibrary.constFind(key);
    if (entry != settingsLibrary.cend())
    {
        switch (entry->defaultValue.userType())
        {
        case QMetaType::QString:
        case QMetaType::Bool:
        case QMetaType::Int:
        case QMetaType::Double:
            return &entry.value();
        }
    }
    error = QCoreApplication::translate("SettingsManager", "Unknown or unsupported option '%1'.").arg(key);
    return nullptr;
}

QVariant getScriptSetting(const SettingsManager &manager, const QString &key, QString &error)
{
    const auto *entry = findScriptSetting(manager, key, error);
    if (!entry)
        return {};

    auto value = manager.getSetting(key);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const bool converted = value.convert(entry->defaultValue.metaType());
#else
    const bool converted = value.convert(entry->defaultValue.userType());
#endif
    if (!converted)
    {
        error = QCoreApplication::translate("SettingsManager", "Could not read the stored value for option '%1'.").arg(key);
        return {};
    }
    return value;
}

QVariant validateScriptSetting(const SettingsManager &manager, const QString &key, const QVariant &value, QString &error)
{
    const auto *entry = findScriptSetting(manager, key, error);
    if (!entry)
        return {};

    const auto type = entry->defaultValue.userType();
    QVariant stored = value;
    if (type == QMetaType::Int || type == QMetaType::Double)
    {
        const auto number = value.toDouble();
        if (value.userType() != QMetaType::Double || !std::isfinite(number))
        {
            error = QCoreApplication::translate("SettingsManager", "Option '%1' requires a non-null number.").arg(key);
            return {};
        }
        if (type == QMetaType::Int)
        {
            if (std::trunc(number) != number || number < std::numeric_limits<int>::min()
                || number > std::numeric_limits<int>::max())
            {
                error = QCoreApplication::translate("SettingsManager", "Option '%1' requires a whole number in the integer range.").arg(key);
                return {};
            }
            const auto integer = static_cast<int>(number);
            if (entry->enumType.isValid() && !entry->enumType.valueToKey(integer))
            {
                error = QCoreApplication::translate("SettingsManager", "Option '%1' has no enum value %2.")
                    .arg(key).arg(integer);
                return {};
            }
            stored = integer;
        }
        if (entry->numericRange)
        {
            const auto [minimum, maximum] = *entry->numericRange;
            if (number < minimum || number > maximum)
            {
                error = QCoreApplication::translate("SettingsManager", "Option '%1' requires a value between %2 and %3.").arg(key).arg(minimum).arg(maximum);
                return {};
            }
        }
    }
    else if (value.userType() != type)
    {
        error = type == QMetaType::Bool
            ? QCoreApplication::translate("SettingsManager", "Option '%1' requires a non-null boolean.").arg(key)
            : QCoreApplication::translate("SettingsManager", "Option '%1' requires a non-null string.").arg(key);
        return {};
    }

    if (type == QMetaType::QString && stored.toString().isNull())
        stored = QStringLiteral("");

    return stored;
}

QString saveScriptSettings(SettingsManager &manager, const QVariantMap &pendingSettings)
{
    QSettings settings;
    settings.beginGroup("options");
    for (auto setting = pendingSettings.cbegin(); setting != pendingSettings.cend(); ++setting)
        settings.setValue(setting.key(), setting.value());

    settings.sync();
    if (settings.status() != QSettings::NoError)
        return QCoreApplication::translate("SettingsManager", "Could not save script settings.");

    manager.loadSettings();
    return {};
}

QVariant getWindowSetting(const MainWindow &window, const QString &key)
{
    if (key == "sortmode")
        return static_cast<int>(window.getSortMode());
    if (key == "sortdescending")
        return window.getSortDescending();
    if (key == "stickyzoom")
        return window.getStickyZoom();
    return {};
}

void applyWindowSettings(MainWindow &window, const QVariantMap &pending)
{
    if (pending.contains("sortmode"))
        window.setSortMode(static_cast<Qv::SortMode>(pending.value("sortmode").toInt()));
    if (pending.contains("sortdescending"))
        window.setSortDescending(pending.value("sortdescending").toBool());
    if (pending.contains("stickyzoom"))
        window.setStickyZoom(pending.value("stickyzoom").toBool());
}

void showScriptError(MainWindow &viewer, const QString &error)
{
    auto *message = new QMessageBox(
        QMessageBox::Critical, QCoreApplication::translate("MainWindow", "SimpScript Error"), error, QMessageBox::Ok, &viewer
    );
    message->setTextFormat(Qt::PlainText);
    message->setAttribute(Qt::WA_DeleteOnClose);
    message->open();
}
}

void QVScriptRunner::runFile(MainWindow &viewer, const QString &path)
{
    QFile scriptFile(path);
    if (!QFileInfo(path).isFile())
    {
        showScriptError(viewer, tr("Script file not found: %1").arg(QDir::toNativeSeparators(path)));
        return;
    }

    // A UTF-8 source uses at most three bytes per UTF-16 code unit, plus an optional BOM.
    constexpr auto maxBytes = 3 * SimpScript::maxSourceLength + 3;
    if (!scriptFile.open(QIODevice::ReadOnly))
    {
        showScriptError(viewer, tr("Could not open script file %1: %2").arg(QDir::toNativeSeparators(path), scriptFile.errorString()));
        return;
    }
    const auto bytes = scriptFile.read(maxBytes + 1);
    if (scriptFile.error() != QFileDevice::NoError)
    {
        showScriptError(viewer, tr("Could not read script file %1: %2").arg(QDir::toNativeSeparators(path), scriptFile.errorString()));
        return;
    }
    if (bytes.size() > maxBytes)
    {
        showScriptError(viewer, tr("Script file is too large: %1").arg(QDir::toNativeSeparators(path)));
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString source = decoder(bytes);
    const bool invalidUtf8 = decoder.hasError();
#else
    QTextCodec::ConverterState state;
    const auto source = QTextCodec::codecForName("UTF-8")->toUnicode(bytes.constData(), bytes.size(), &state);
    const bool invalidUtf8 = state.invalidChars || state.remainingChars;
#endif
    if (invalidUtf8)
    {
        showScriptError(viewer, tr("Script file is not valid UTF-8: %1").arg(QDir::toNativeSeparators(path)));
        return;
    }

    runText(viewer, source);
}

void QVScriptRunner::runText(MainWindow &viewer, const QString &source)
{
    const QPointer<MainWindow> window(&viewer);
    const auto closed = tr("The viewer window closed during script execution.");
    QVariantMap pendingSettings;
    QVariantMap pendingWindowSettings;
    const auto readWindowSetting = [window, closed](const QVariant &argument, QString &error) -> QVariant {
        if (!window)
        {
            error = closed;
            return {};
        }
        if (argument.userType() != QMetaType::QString)
        {
            error = tr("Expected a non-null string option key.");
            return {};
        }

        const auto key = argument.toString();
        const auto value = getWindowSetting(*window, key);
        if (!value.isValid())
            error = tr("Unknown or unsupported window option '%1'.").arg(key);
        return value;
    };
    auto error = SimpScript::run(source, {
        {"window.getSetting", {"key"}, [&pendingWindowSettings, &readWindowSetting](
            const QVariantList &arguments, QString &error
        ) -> QVariant {
            const auto value = readWindowSetting(arguments.front(), error);
            if (!value.isValid())
                return {};
            return pendingWindowSettings.value(arguments.front().toString(), value);
        }, true},
        {"window.setSetting", {"key", "value"}, [&pendingWindowSettings, &readWindowSetting](
            const QVariantList &arguments, QString &error
        ) -> QVariant {
            if (!readWindowSetting(arguments.front(), error).isValid())
                return {};
            const auto key = arguments.front().toString();
            const auto value = validateScriptSetting(qvApp->getSettingsManager(), key, arguments.at(1), error);
            if (value.isValid())
                pendingWindowSettings.insert(key, value);
            return {};
        }},
        {"window.showMessage", {"message"}, [window, closed](const QVariantList &arguments, QString &error) -> QVariant {
            if (!window)
            {
                error = closed;
                return {};
            }
            if (arguments.front().userType() != QMetaType::QString)
            {
                error = tr("Expected a non-null string message.");
                return {};
            }

            window->showStatusMessage(arguments.front().toString());
            return {};
        }},
        {"convert.toString", {"value"}, [](const QVariantList &arguments, QString &error) -> QVariant {
            const auto &value = arguments.front();
            switch (value.userType())
            {
            case QMetaType::UnknownType: return QStringLiteral("null");
            case QMetaType::QString: return value;
            case QMetaType::Double: return QString::number(value.toDouble(), 'g', QLocale::FloatingPointShortest);
            case QMetaType::Bool: return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
            default:
                error = tr("Expected a string, number, boolean, or null.");
                return {};
            }
        }, true},
        {"app.getSetting", {"key"}, [&pendingSettings](const QVariantList &arguments, QString &error) -> QVariant {
            if (arguments.front().userType() != QMetaType::QString)
            {
                error = tr("Expected a non-null string option key.");
                return {};
            }
            const auto key = arguments.front().toString();
            const auto pending = pendingSettings.constFind(key);
            if (pending != pendingSettings.cend())
                return pending.value();

            return getScriptSetting(qvApp->getSettingsManager(), key, error);
        }, true},
        {"app.setSetting", {"key", "value"}, [&pendingSettings](const QVariantList &arguments, QString &error) -> QVariant {
            if (arguments.front().userType() != QMetaType::QString)
            {
                error = tr("Expected a non-null string option key.");
                return {};
            }
            const auto key = arguments.front().toString();
            const auto value = validateScriptSetting(qvApp->getSettingsManager(), key, arguments.at(1), error);
            if (value.isValid())
                pendingSettings.insert(key, value);
            return {};
        }}
    });
    if (error.isEmpty() && !pendingSettings.isEmpty())
        error = saveScriptSettings(qvApp->getSettingsManager(), pendingSettings);
    if (error.isEmpty() && window)
        applyWindowSettings(*window, pendingWindowSettings);
    if (!error.isEmpty() && window)
        showScriptError(*window, error);
}
