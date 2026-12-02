#include "settingsmanager.h"
#include "customcommand.h"
#include "qvnamespace.h"

#include <QSettings>
#include <QTranslator>
#include <QLocale>
#include <QCoreApplication>
#include <QDir>

#include <QDebug>

SettingsManager::SettingsManager(QObject *parent) : QObject(parent)
{
    initializeSettingsLibrary();
    loadSettings();
    loadTranslations();
}

QString SettingsManager::getSystemLanguage() const
{
    auto entries = QDir(":/i18n/").entryList();
    entries.prepend("qview_en.ts");
    const auto centries = entries;

    const auto languages = QLocale::system().uiLanguages();
    for (auto language : languages)
    {
        language.replace('-', '_');
        const auto countryless = language.left(2);

        for (auto entry : centries)
        {
            entry.remove(0, 6);
            entry.remove(entry.length()-3, 3);

            if (entry == language)
                return language;

            if (entry == countryless)
                return countryless;
        }
    }
    return "en";
}

void SettingsManager::loadTranslations()
{
    QString language = getString("language");
    if (language == "system")
        language = getSystemLanguage();

    if (language == "en")
        return;

    if (qtTranslator.load(QLocale(language), "qtbase", "_", ":/qt-translations"))
        QCoreApplication::installTranslator(&qtTranslator);

    if (appTranslator.load("qview_" + language + ".qm", ":/i18n"))
        QCoreApplication::installTranslator(&appTranslator);
}

void SettingsManager::loadSettings()
{
    QSettings settings;
    settings.beginGroup("options");
    bool changed = false;

    const auto keys = settingsLibrary.keys();
    for (const auto &key : keys)
    {
        auto &setting = settingsLibrary[key];
        if (setting.value != settings.value(key, setting.defaultValue))
            changed = true;

        setting.value = settings.value(key, setting.defaultValue);
    }

    if (changed)
        emit settingsUpdated();
}

const QVariant SettingsManager::getSetting(const QString &key, bool defaults) const
{
    auto value = settingsLibrary.value(key);

    if (!defaults && !value.value.isNull())
        return value.value;

    if (!value.defaultValue.isNull())
        return value.defaultValue;

    qWarning() << "Error: Invalid settings key: " + key;
    return QVariant();
}

bool SettingsManager::getBoolean(const QString &key, bool defaults) const
{
    auto value = getSetting(key, defaults);

    if (value.canConvert<bool>())
        return value.value<bool>();

    qWarning() << "Error: Can't convert setting key " + key + " to bool";
    return false;
}

int SettingsManager::getInteger(const QString &key, bool defaults) const
{
    auto value = getSetting(key, defaults);

    if (value.canConvert<int>())
        return value.value<int>();

    qWarning() << "Error: Can't convert setting key " + key + " to int";
    return 0;
}

double SettingsManager::getDouble(const QString &key, bool defaults) const
{
    auto value = getSetting(key, defaults);

    if (value.canConvert<double>())
        return value.value<double>();

    qWarning() << "Error: Can't convert setting key " + key + " to double";
    return 0;
}

const QString SettingsManager::getString(const QString &key, bool defaults) const
{
    auto value = getSetting(key, defaults);

    if (value.canConvert<QString>())
        return value.value<QString>();

    qWarning() << "Error: Can't convert setting key " + key + " to string";
    return "";
}

bool SettingsManager::isDefault(const QString &key) const
{
    return getSetting(key) == getSetting(key, true);
}

void SettingsManager::migrateOldSettings()
{
    if (!QSettings().contains("firstlaunch"))
        copyFromOfficial();

    QSettings settings;

    if (!settings.contains("shortcuts/stickyzoom") && settings.contains("shortcuts/navresetszoom"))
    {
        settings.setValue("shortcuts/stickyzoom", settings.value("shortcuts/navresetszoom"));
    }

    settings.beginGroup("options");

    if (!settings.contains("smoothscalingmode") && settings.contains("filteringenabled"))
    {
        const auto value =
            settings.value("scalingenabled").toBool() ? Qv::SmoothScalingMode::Expensive :
            settings.value("filteringenabled").toBool() ? Qv::SmoothScalingMode::Bilinear :
            Qv::SmoothScalingMode::Disabled;
        settings.setValue("smoothscalingmode", static_cast<int>(value));
    }

    if (!settings.contains("stickyzoom") && settings.contains("navresetszoom"))
    {
        settings.setValue("stickyzoom", !settings.value("navresetszoom").toBool());
    }
}

void SettingsManager::copyFromOfficial()
{
    const QSet<QString> keysToSkip = []()
    {
#ifdef Q_OS_MACOS
        QList<QString> systemDefaultKeys = QSettings{"qView", "NonExistent"}.allKeys();
        return QSet<QString>{systemDefaultKeys.begin(), systemDefaultKeys.end()};
#else
        return QSet<QString>();
#endif
    }();
    QSettings src{"qView", "qView"};
    QSettings dst{};

    for (const QString &key : src.allKeys())
    {
        if (keysToSkip.contains(key)) continue;
        dst.setValue(key, src.value(key));
    }
}

void SettingsManager::initializeSettingsLibrary()
{
    const auto enumSetting = [](auto defaultValue) {
        return SSetting{static_cast<int>(defaultValue), {}, std::nullopt,
            QMetaEnum::fromType<decltype(defaultValue)>()};
    };

    // Window
    settingsLibrary.insert("bgcolorenabled", {true, {}});
    settingsLibrary.insert("bgcolor", {"#212121", {}});
    settingsLibrary.insert("checkerboardbackground", {false, {}});
    settingsLibrary.insert("titlebarmode", enumSetting(Qv::TitleBarText::Minimal));
    settingsLibrary.insert("customtitlebartext", {"%z - %n", {}});
    settingsLibrary.insert("windowresizemode", enumSetting(Qv::WindowResizeMode::WhenLaunching));
    settingsLibrary.insert("aftermatchingsizemode", enumSetting(Qv::AfterMatchingSize::CenterOnPrevious));
    settingsLibrary.insert("minwindowresizedpercentage", {20, {}, {{0, 100}}});
    settingsLibrary.insert("maxwindowresizedpercentage", {70, {}, {{0, 100}}});
    settingsLibrary.insert("titlebaralwaysdark", {false, {}});
    settingsLibrary.insert("quitonlastwindow", {false, {}});
    settingsLibrary.insert("menubarenabled", {false, {}});
    settingsLibrary.insert("fullscreendetails", {false, {}});
#if defined Q_OS_MACOS && QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
    settingsLibrary.insert("mainmenuicons", {false, {}});
    settingsLibrary.insert("contextmenuicons", {false, {}});
#else
    settingsLibrary.insert("mainmenuicons", {true, {}});
    settingsLibrary.insert("contextmenuicons", {true, {}});
#endif
    settingsLibrary.insert("submenuicons", {true, {}});
    settingsLibrary.insert("slideshowkeepswindowontop", {false, {}});
    settingsLibrary.insert("reusewindow", {false, {}});
    settingsLibrary.insert("persistsession", {false, {}});
    // Image
    settingsLibrary.insert("smoothscalingmode", enumSetting(Qv::SmoothScalingMode::Expensive));
    settingsLibrary.insert("scalingtwoenabled", {true, {}});
    settingsLibrary.insert("smoothscalinglimitenabled", {false, {}});
    settingsLibrary.insert("smoothscalinglimitpercent", {400, {}, {{100, 6400}}});
    settingsLibrary.insert("scalefactor", {25, {}, {{1, 200}}});
    settingsLibrary.insert("cursorzoom", {true, {}});
    settingsLibrary.insert("stickyzoom", {false, {}});
#ifdef Q_OS_MACOS
    // Usually not desired due to the way macOS does DPI scaling
    settingsLibrary.insert("onetoonepixelsizing", {false, {}});
#else
    settingsLibrary.insert("onetoonepixelsizing", {true, {}});
#endif
    settingsLibrary.insert("calculatedzoommode", enumSetting(Qv::CalculatedZoomMode::ZoomToFit));
    settingsLibrary.insert("fitzoomlimitenabled", {false, {}});
    settingsLibrary.insert("fitzoomlimitpercent", {100, {}, {{100, 800}}});
    settingsLibrary.insert("fitoverscan", {0, {}, {{-5, 5}}});
    settingsLibrary.insert("constrainimageposition", {true, {}});
    settingsLibrary.insert("constraincentersmallimage", {true, {}});
    settingsLibrary.insert("disabledelayedconstraint", {false, {}});
    settingsLibrary.insert("originalsizeastoggle", {false, {}});
    settingsLibrary.insert("colorspaceconversion", enumSetting(Qv::ColorSpaceConversion::AutoDetect));
    // Miscellaneous
    settingsLibrary.insert("language", {"system", {}});
    settingsLibrary.insert("sortmode", enumSetting(Qv::SortMode::Name));
    settingsLibrary.insert("sortdescending", {false, {}});
    settingsLibrary.insert("preloadingmode", enumSetting(Qv::PreloadMode::Adjacent));
    settingsLibrary.insert("jumpdistance", {15, {}, {{5, 250}}});
    settingsLibrary.insert("navspeed", {50, {}, {{0, 500}}});
    settingsLibrary.insert("loopfoldersenabled", {true, {}});
    settingsLibrary.insert("slideshowdirection", enumSetting(Qv::SlideshowDirection::Forward));
    settingsLibrary.insert("slideshowtimer", {5.0, {}, {{0.1, 999.9}}});
    settingsLibrary.insert("afterdelete", enumSetting(Qv::AfterDelete::MoveForward));
    settingsLibrary.insert("askdelete", {true, {}});
    settingsLibrary.insert("allowmimecontentdetection", {false, {}});
    settingsLibrary.insert("skiphidden", {false, {}});
    settingsLibrary.insert("saverecents", {true, {}});
    settingsLibrary.insert("updatenotifications", {false, {}});
    // Formats
    settingsLibrary.insert("disabledfileextensions", {"", {}});
    // Mouse
    settingsLibrary.insert("navigationregionsenabled", {false, {}});
    settingsLibrary.insert("viewportdoubleclickaction", enumSetting(Qv::ViewportClickAction::ToggleFullScreen));
    settingsLibrary.insert("viewportaltdoubleclickaction", enumSetting(Qv::ViewportClickAction::ToggleTitlebarHidden));
    settingsLibrary.insert("viewportdragaction", enumSetting(Qv::ViewportDragAction::Pan));
    settingsLibrary.insert("viewportaltdragaction", enumSetting(Qv::ViewportDragAction::MoveWindow));
    settingsLibrary.insert("viewportmiddlebuttonmode", enumSetting(Qv::ClickOrDrag::Click));
    settingsLibrary.insert("viewportmiddleclickaction", enumSetting(Qv::ViewportClickAction::ZoomToFit));
    settingsLibrary.insert("viewportaltmiddleclickaction", enumSetting(Qv::ViewportClickAction::OriginalSize));
    settingsLibrary.insert("viewportmiddledragaction", enumSetting(Qv::ViewportDragAction::Pan));
    settingsLibrary.insert("viewportaltmiddledragaction", enumSetting(Qv::ViewportDragAction::MoveWindow));
    settingsLibrary.insert("viewportverticalscrollaction", enumSetting(Qv::ViewportScrollAction::Zoom));
    settingsLibrary.insert("viewporthorizontalscrollaction", enumSetting(Qv::ViewportScrollAction::Navigate));
    settingsLibrary.insert("viewportaltverticalscrollaction", enumSetting(Qv::ViewportScrollAction::Pan));
    settingsLibrary.insert("viewportalthorizontalscrollaction", enumSetting(Qv::ViewportScrollAction::Pan));
#ifdef Q_OS_MACOS
    // Works best with touchpads that accurately report ScrollPhase (macOS only currently)
    settingsLibrary.insert("scrollactioncooldown", {true, {}});
#else
    settingsLibrary.insert("scrollactioncooldown", {false, {}});
#endif
    settingsLibrary.insert("cursorautohidefullscreenenabled", {true, {}});
    settingsLibrary.insert("cursorautohidefullscreendelay", {2.0, {}, {{1, 99}}});
    settingsLibrary.insert(CustomCommand::settingKey, {QVariantList{}, {}});
}
