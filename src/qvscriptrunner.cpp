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

void applyWindowSettings(MainWindow &window, const QVariantMap &pending)
{
    if (pending.contains("sortmode"))
        window.setSortMode(static_cast<Qv::SortMode>(pending.value("sortmode").toInt()));
    if (pending.contains("sortdescending"))
        window.setSortDescending(pending.value("sortdescending").toBool());
    if (pending.contains("stickyzoom"))
        window.setStickyZoom(pending.value("stickyzoom").toBool());
}

void showScriptError(MainWindow &viewer, const QString &error, bool showCommandDocs = false)
{
    auto *message = new QMessageBox(
        QMessageBox::Critical, QCoreApplication::translate("MainWindow", "SimpScript Error"), error, QMessageBox::Ok, &viewer
    );
    message->setTextFormat(Qt::PlainText);
    if (showCommandDocs)
    {
        message->setTextFormat(Qt::RichText);
        message->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        message->setText(error.toHtmlEscaped() + QStringLiteral("<br><br><a href=\""
            "https://github.com/jdpurcell/qView/blob/master/docs/CustomCommands.md\">")
            + QVScriptRunner::tr("Custom Commands documentation").toHtmlEscaped() + QStringLiteral("</a>"));
    }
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
    using SimpScript::Collection;
    using SimpScript::Value;

    const auto settingKey = [](const Value &key, QString &error) -> const QString * {
        const auto *name = key.getIf<QString>();
        if (!name)
            error = tr("Expected a non-null string option key.");
        return name;
    };
    const auto settingsDescription = std::make_shared<const SimpScript::CollectionDescription>(
        SimpScript::CollectionDescription{{
            [&pendingSettings, &settingKey](const Collection *, const Value &key, QString &error) -> Value {
                const auto *name = settingKey(key, error);
                if (!name)
                    return {};
                const auto pending = pendingSettings.constFind(*name);
                return Value::fromScalar(pending != pendingSettings.cend() ? *pending
                    : getScriptSetting(qvApp->getSettingsManager(), *name, error));
            },
            [&pendingSettings, &settingKey](const Collection *, const Value &key, const Value &value, QString &error) {
                const auto *name = settingKey(key, error);
                if (!name)
                    return;
                const auto stored = validateScriptSetting(qvApp->getSettingsManager(), *name, value.toScalar(), error);
                if (stored.isValid())
                    pendingSettings.insert(*name, stored);
            },
            {}
        }, {}, {}}
    );
    const auto settings = std::make_shared<const Collection>(Collection{settingsDescription, {}});
    const auto windowProperty = [window, closed, &pendingWindowSettings](const QString &name, const QString &key, auto read) {
        return SimpScript::HostProperty{name, {
            [window, closed, &pendingWindowSettings, key, read](const Collection *, const Value &, QString &error) -> Value {
                if (!window)
                {
                    error = closed;
                    return {};
                }
                const auto pending = pendingWindowSettings.constFind(key);
                return Value::fromScalar(pending != pendingWindowSettings.cend() ? *pending : QVariant::fromValue(std::invoke(read, *window)));
            },
            [window, closed, &pendingWindowSettings, key](const Collection *, const Value &, const Value &value, QString &error) {
                if (!window)
                {
                    error = closed;
                    return;
                }
                const auto stored = validateScriptSetting(qvApp->getSettingsManager(), key, value.toScalar(), error);
                if (stored.isValid())
                    pendingWindowSettings.insert(key, stored);
            },
            {}
        }};
    };

    bool showCommandDocs = false;
    auto error = SimpScript::run(source, {
        {"window.showMessage", {"message"}, [window, closed](const QList<Value> &arguments, QString &error) -> Value {
            if (!window)
            {
                error = closed;
                return {};
            }
            const auto *message = arguments.front().getIf<QString>();
            if (!message)
            {
                error = tr("Expected a non-null string message.");
                return {};
            }

            window->showStatusMessage(*message);
            return {};
        }},
        {"utils.convert.toString", {"value"}, [](const QList<Value> &arguments, QString &error) -> Value {
            const auto &value = arguments.front();
            if (value.isNull())
                return Value::string(QStringLiteral("null"));
            if (value.type() == SimpScript::Type::String)
                return value;
            if (const auto *number = value.getIf<double>())
                return Value::string(QString::number(*number, 'g', QLocale::FloatingPointShortest));
            if (const auto *flag = value.getIf<bool>())
                return Value::string(*flag ? QStringLiteral("true") : QStringLiteral("false"));
            error = tr("Expected a string, number, boolean, or null.");
            return {};
        }, true, {}, {SimpScript::Type::String, SimpScript::Type::Number, SimpScript::Type::Boolean}}
    }, {
        {"app.@settings", {
            [settings](const Collection *, const Value &, QString &) -> Value {
                return Value::collection(settings);
            },
            {},
            settingsDescription
        }},
        windowProperty("window.@sortMode", "sortmode", [](const MainWindow &view) {
            return static_cast<int>(view.getSortMode());
        }),
        windowProperty("window.@sortDescending", "sortdescending", &MainWindow::getSortDescending),
        windowProperty("window.@stickyZoom", "stickyzoom", &MainWindow::getStickyZoom)
    }, [&showCommandDocs](const QString &name) -> QString {
        if (name == "app.getSetting" || name == "app.setSetting")
        {
            showCommandDocs = true;
            return tr("'%1' was removed. Read and write app-wide settings with app.@settings[\"key\"].").arg(name);
        }
        if (name == "window.getSetting" || name == "window.setSetting")
        {
            showCommandDocs = true;
            return tr("'%1' was removed. Use window.@sortMode, window.@sortDescending, or window.@stickyZoom.").arg(name);
        }
        return {};
    });
    if (error.isEmpty() && !pendingSettings.isEmpty())
        error = saveScriptSettings(qvApp->getSettingsManager(), pendingSettings);
    if (error.isEmpty() && window)
        applyWindowSettings(*window, pendingWindowSettings);
    if (!error.isEmpty() && window)
        showScriptError(*window, error, showCommandDocs);
}
