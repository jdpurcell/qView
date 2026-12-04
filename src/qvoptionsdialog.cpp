#include "qvoptionsdialog.h"
#include "ui_qvoptionsdialog.h"
#include "qvapplication.h"
#include "qvshortcutdialog.h"
#include "customcommand.h"
#include "simpscript.h"
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHeaderView>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QRegularExpression>
#include <QColorDialog>
#include <QPalette>
#include <QScreen>
#include <QMessageBox>
#include <QSettings>
#include <QSyntaxHighlighter>
#include <QWindow>

#include <QDebug>

namespace
{
QSyntaxHighlighter *createScriptHighlighter(QPlainTextEdit *editor);

QTableWidget *createCommandsTable(QWidget *parent);

void restoreDialogSize(QDialog &dialog, const QSize &savedSize)
{
    if (savedSize.isEmpty())
        return;

    const auto *parent = dialog.parentWidget();
    const auto *screen = parent ? parent->screen() : dialog.screen();
    dialog.resize(screen ? savedSize.boundedTo(screen->availableGeometry().size()) : savedSize);
}
}

QVOptionsDialog::QVOptionsDialog(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::QVOptionsDialog)
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & (~Qt::WindowContextHelpButtonHint | Qt::CustomizeWindowHint));

    resize(650, 550);

    connect(ui->categoryList, &QListWidget::currentRowChanged, this, [this](int currentRow) { ui->stackedWidget->setCurrentIndex(currentRow); });
    connect(ui->buttonBox, &QDialogButtonBox::clicked, this, &QVOptionsDialog::buttonBoxClicked);
    connect(ui->shortcutsTable, &QTableWidget::cellDoubleClicked, this, &QVOptionsDialog::shortcutCellDoubleClicked);
    connect(ui->bgColorCheckbox, &QCheckBox::checkStateChanged, this, &QVOptionsDialog::bgColorCheckboxCheckStateChanged);
    connect(ui->mainMenuIconsCheckbox, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) { restartNotifyForCheckbox("mainmenuicons", state); });
    connect(ui->contextMenuIconsCheckbox, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) { restartNotifyForCheckbox("contextmenuicons", state); });
    connect(ui->submenuIconsCheckbox, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) { restartNotifyForCheckbox("submenuicons", state); });
    connect(ui->smoothScalingLimitCheckbox, &QCheckBox::checkStateChanged, this, &QVOptionsDialog::smoothScalingLimitCheckboxCheckStateChanged);
    connect(ui->fitZoomLimitCheckbox, &QCheckBox::checkStateChanged, this, &QVOptionsDialog::fitZoomLimitCheckboxCheckStateChanged);
    connect(ui->constrainImagePositionCheckbox, &QCheckBox::checkStateChanged, this, &QVOptionsDialog::constrainImagePositionCheckboxCheckStateChanged);
    connect(ui->cursorAutoHideFullscreenCheckbox, &QCheckBox::checkStateChanged, this, &QVOptionsDialog::cursorAutoHideFullscreenCheckboxCheckStateChanged);
    connect(ui->middleButtonModeClickRadioButton, &QRadioButton::clicked, this, &QVOptionsDialog::middleButtonModeChanged);
    connect(ui->middleButtonModeDragRadioButton, &QRadioButton::clicked, this, &QVOptionsDialog::middleButtonModeChanged);
    connect(ui->titlebarComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &QVOptionsDialog::titlebarComboBoxCurrentIndexChanged);
    connect(ui->smoothScalingComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &QVOptionsDialog::smoothScalingComboBoxCurrentIndexChanged);
    connect(ui->langComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &QVOptionsDialog::languageComboBoxCurrentIndexChanged);
    connect(ui->formatsTable, &QTableWidget::itemChanged, this, &QVOptionsDialog::formatsItemChanged);

    QSettings settings;

    setupCommandsPage();
    customizePalette();
    populateCategories(settings.value("optionstab", 1).toInt());
    populateComboBoxes();
    populateLanguages();

    // Platform specific behaviors
#ifdef Q_OS_MACOS
    restoreGeometry(settings.value("optionsgeometry").toByteArray());

    if (QOperatingSystemVersion::current() < QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13))
        setWindowTitle(tr("Preferences"));
#else
    setWindowModality(Qt::WindowModal);
    restoreDialogSize(*this, settings.value("optionssize").toSize());
#endif

    // Platform specific settings
#ifdef Q_OS_MACOS
    ui->menubarCheckbox->hide();
#else
    ui->reuseWindowCheckbox->hide();
    ui->darkTitlebarCheckbox->hide();
    ui->quitOnLastWindowCheckbox->hide();
#endif

    if (!QVApplication::supportsSessionPersistence())
        ui->persistSessionCheckbox->hide();

    QString ctrlKeyName = QKeySequence(Qt::CTRL).toString(QKeySequence::NativeText).replace(QRegularExpression("\\+$"), "");
    ui->altDoubleClickLabel->setText(tr("%1 + Double Click:").arg(ctrlKeyName));
    ui->altDragLabel->setText(tr("%1 + Drag:").arg(ctrlKeyName));
    ui->altMiddleClickLabel->setText(tr("%1 + Middle Click:").arg(ctrlKeyName));
    ui->altMiddleDragLabel->setText(tr("%1 + Middle Drag:").arg(ctrlKeyName));
    ui->altVerticalScrollLabel->setText(tr("%1 + Vertical Scroll:").arg(ctrlKeyName));
    ui->altHorizontalScrollLabel->setText(tr("%1 + Horizontal Scroll:").arg(ctrlKeyName));

    syncSettings(false, true);
    syncShortcuts();
    syncFormats();
    updateButtonBox();

    isInitialLoad = false;
}

QVOptionsDialog::~QVOptionsDialog()
{
    delete ui;
}

void QVOptionsDialog::done(int r)
{
    QSettings settings;
#ifdef Q_OS_MACOS
    settings.setValue("optionsgeometry", saveGeometry());
#else
    settings.setValue("optionssize", size());
#endif
    settings.setValue("optionstab", ui->categoryList->currentRow());

    QDialog::done(r);
}

void QVOptionsDialog::showEvent(QShowEvent *event)
{
#ifdef Q_OS_MACOS
    // On macOS, we don't make this dialog modal, so make sure it doesn't get covered by on top windows
    const auto updateWindowOnTop = [this]() {
        windowHandle()->setFlag(Qt::WindowStaysOnTopHint, qvApp->foundOnTopWindow());
    };
    updateWindowOnTop();
    connect(qvApp, &QVApplication::windowOnTopChanged, this, updateWindowOnTop);
#endif

    QDialog::showEvent(event);
}

void QVOptionsDialog::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange)
    {
        customizePalette();
        populateCategories(ui->categoryList->currentRow());
    }
    QDialog::changeEvent(event);
}

void QVOptionsDialog::modifySetting(QString key, QVariant value)
{
    transientSettings.insert(key, value);
    updateButtonBox();
}

void QVOptionsDialog::saveSettings()
{
    QSettings settings;

    settings.beginGroup("options");

    const auto keys = transientSettings.keys();
    for (const auto &key : keys)
    {
        const auto &value = transientSettings[key];
        settings.setValue(key, value);
    }

    settings.setValue(CustomCommand::settingKey, transientCommands);
    settings.setValue("disabledfileextensions", Qv::setToList(transientDisabledFileExtensions).join(';'));

    settings.endGroup();

    settings.beginGroup("shortcuts");

    const auto &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < transientShortcuts.length(); i++)
    {
        settings.setValue(shortcutsList.value(i).name, transientShortcuts.value(i));
    }

    qvApp->getShortcutManager().updateShortcuts();
    qvApp->getSettingsManager().loadSettings();
}

void QVOptionsDialog::syncSettings(bool defaults, bool makeConnections)
{
    auto &settingsManager = qvApp->getSettingsManager();
    settingsManager.loadSettings();

    // bgcolorenabled
    syncCheckbox(ui->bgColorCheckbox, "bgcolorenabled", defaults, makeConnections);
    bgColorCheckboxCheckStateChanged(ui->bgColorCheckbox->checkState());
    // bgcolor
    ui->bgColorButton->setText(settingsManager.getString("bgcolor", defaults));
    transientSettings.insert("bgcolor", ui->bgColorButton->text());
    updateBgColorButton();
    connect(ui->bgColorButton, &QPushButton::clicked, this, &QVOptionsDialog::bgColorButtonClicked);
    // checkerboardbackground
    syncCheckbox(ui->checkerboardBackgroundCheckbox, "checkerboardbackground", defaults, makeConnections);
    // titlebarmode
    syncComboBox(ui->titlebarComboBox, "titlebarmode", defaults, makeConnections);
    // customtitlebartext
    syncLineEdit(ui->customTitlebarLineEdit, "customtitlebartext", defaults, makeConnections);
    // windowresizemode
    syncComboBox(ui->windowResizeComboBox, "windowresizemode", defaults, makeConnections);
    // aftermatchingsize
    syncComboBox(ui->afterMatchingSizeComboBox, "aftermatchingsizemode", defaults, makeConnections);
    // minwindowresizedpercentage
    syncSpinBox(ui->minWindowResizeSpinBox, "minwindowresizedpercentage", defaults, makeConnections);
    // maxwindowresizedperecentage
    syncSpinBox(ui->maxWindowResizeSpinBox, "maxwindowresizedpercentage", defaults, makeConnections);
    // titlebaralwaysdark
    syncCheckbox(ui->darkTitlebarCheckbox, "titlebaralwaysdark", defaults, makeConnections);
    // quitonlastwindow
    syncCheckbox(ui->quitOnLastWindowCheckbox, "quitonlastwindow", defaults, makeConnections);
    // menubarenabled
    syncCheckbox(ui->menubarCheckbox, "menubarenabled", defaults, makeConnections);
    // fullscreendetails
    syncCheckbox(ui->detailsInFullscreen, "fullscreendetails", defaults, makeConnections);
    // mainmenuicons
    syncCheckbox(ui->mainMenuIconsCheckbox, "mainmenuicons", defaults, makeConnections);
    // contextmenuicons
    syncCheckbox(ui->contextMenuIconsCheckbox, "contextmenuicons", defaults, makeConnections);
    // submenuicons
    syncCheckbox(ui->submenuIconsCheckbox, "submenuicons", defaults, makeConnections);
    // slideshowkeepswindowontop
    syncCheckbox(ui->slideshowKeepsWindowOnTopCheckbox, "slideshowkeepswindowontop", defaults, makeConnections);
    // reusewindow
    syncCheckbox(ui->reuseWindowCheckbox, "reusewindow", defaults, makeConnections);
    // persistsession
    syncCheckbox(ui->persistSessionCheckbox, "persistsession", defaults, makeConnections);
    // smoothscalingmode
    syncComboBox(ui->smoothScalingComboBox, "smoothscalingmode", defaults, makeConnections);
    // scalingtwoenabled
    syncCheckbox(ui->scalingTwoCheckbox, "scalingtwoenabled", defaults, makeConnections);
    // smoothscalinglimitenabled
    syncCheckbox(ui->smoothScalingLimitCheckbox, "smoothscalinglimitenabled", defaults, makeConnections);
    // smoothscalinglimitpercent
    syncSpinBox(ui->smoothScalingLimitSpinBox, "smoothscalinglimitpercent", defaults, makeConnections);
    // scalefactor
    syncSpinBox(ui->scaleFactorSpinBox, "scalefactor", defaults, makeConnections);
    // cursorzoom
    syncCheckbox(ui->cursorZoomCheckbox, "cursorzoom", defaults, makeConnections);
    // onetoonepixelsizing
    syncCheckbox(ui->oneToOnePixelSizingCheckbox, "onetoonepixelsizing", defaults, makeConnections);
    // calculatedzoommode
    syncComboBox(ui->zoomDefaultComboBox, "calculatedzoommode", defaults, makeConnections);
    // fitzoomlimitenabled
    syncCheckbox(ui->fitZoomLimitCheckbox, "fitzoomlimitenabled", defaults, makeConnections);
    fitZoomLimitCheckboxCheckStateChanged(ui->fitZoomLimitCheckbox->checkState());
    // fitzoomlimitpercent
    syncSpinBox(ui->fitZoomLimitSpinBox, "fitzoomlimitpercent", defaults, makeConnections);
    // fitoverscan
    syncSpinBox(ui->fitOverscanSpinBox, "fitoverscan", defaults, makeConnections);
    // stickyzoom
    syncCheckbox(ui->stickyZoomCheckbox, "stickyzoom", defaults, makeConnections);
    // constrainimageposition
    syncCheckbox(ui->constrainImagePositionCheckbox, "constrainimageposition", defaults, makeConnections);
    constrainImagePositionCheckboxCheckStateChanged(ui->constrainImagePositionCheckbox->checkState());
    // constraincentersmallimage
    syncCheckbox(ui->constrainCentersSmallImageCheckbox, "constraincentersmallimage", defaults, makeConnections);
    // originalsizeastoggle
    syncCheckbox(ui->originalSizeAsToggleCheckbox, "originalsizeastoggle", defaults, makeConnections);
    // colorspaceconversion
    syncComboBox(ui->colorSpaceConversionComboBox, "colorspaceconversion", defaults, makeConnections);
    // language
    syncComboBox(ui->langComboBox, "language", defaults, makeConnections);
    // sortmode
    syncComboBox(ui->sortComboBox, "sortmode", defaults, makeConnections);
    // sortdescending
    syncRadioButtons({ui->descendingRadioButton0, ui->descendingRadioButton1}, "sortdescending", defaults, makeConnections);
    // preloadingmode
    syncComboBox(ui->preloadingComboBox, "preloadingmode", defaults, makeConnections);
    // jumpdistance
    syncSpinBox(ui->jumpDistanceSpinBox, "jumpdistance", defaults, makeConnections);
    // navspeed
    syncSpinBox(ui->navSpeedSpinBox, "navspeed", defaults, makeConnections);
    // loopfolders
    syncCheckbox(ui->loopFoldersCheckbox, "loopfoldersenabled", defaults, makeConnections);
    // slideshowdirection
    syncComboBox(ui->slideshowDirectionComboBox, "slideshowdirection", defaults, makeConnections);
    // slideshowtimer
    syncDoubleSpinBox(ui->slideshowTimerSpinBox, "slideshowtimer", defaults, makeConnections);
    // afterdelete
    syncComboBox(ui->afterDeletionComboBox, "afterdelete", defaults, makeConnections);
    // askdelete
    syncCheckbox(ui->askDeleteCheckbox, "askdelete", defaults, makeConnections);
    // allowmimecontentdetection
    syncCheckbox(ui->mimeContentDetectionCheckbox, "allowmimecontentdetection", defaults, makeConnections);
    // skiphidden
    syncCheckbox(ui->skipHiddenCheckbox, "skiphidden", defaults, makeConnections);
    // saverecents
    syncCheckbox(ui->saveRecentsCheckbox, "saverecents", defaults, makeConnections);
    // updatenotifications
    syncCheckbox(ui->updateCheckbox, "updatenotifications", defaults, makeConnections);

    // mouse actions
    syncCheckbox(ui->navigationRegionsCheckbox, "navigationregionsenabled", defaults, makeConnections);
    syncComboBox(ui->doubleClickComboBox, "viewportdoubleclickaction", defaults, makeConnections);
    syncComboBox(ui->altDoubleClickComboBox, "viewportaltdoubleclickaction", defaults, makeConnections);
    syncComboBox(ui->dragComboBox, "viewportdragaction", defaults, makeConnections);
    syncComboBox(ui->altDragComboBox, "viewportaltdragaction", defaults, makeConnections);
    syncRadioButtons({ui->middleButtonModeClickRadioButton, ui->middleButtonModeDragRadioButton}, "viewportmiddlebuttonmode", defaults, makeConnections);
    middleButtonModeChanged();
    syncComboBox(ui->middleClickComboBox, "viewportmiddleclickaction", defaults, makeConnections);
    syncComboBox(ui->altMiddleClickComboBox, "viewportaltmiddleclickaction", defaults, makeConnections);
    syncComboBox(ui->middleDragComboBox, "viewportmiddledragaction", defaults, makeConnections);
    syncComboBox(ui->altMiddleDragComboBox, "viewportaltmiddledragaction", defaults, makeConnections);
    syncComboBox(ui->verticalScrollComboBox, "viewportverticalscrollaction", defaults, makeConnections);
    syncComboBox(ui->horizontalScrollComboBox, "viewporthorizontalscrollaction", defaults, makeConnections);
    syncComboBox(ui->altVerticalScrollComboBox, "viewportaltverticalscrollaction", defaults, makeConnections);
    syncComboBox(ui->altHorizontalScrollComboBox, "viewportalthorizontalscrollaction", defaults, makeConnections);
    syncCheckbox(ui->scrollActionCooldownCheckbox, "scrollactioncooldown", defaults, makeConnections);
    syncCheckbox(ui->cursorAutoHideFullscreenCheckbox, "cursorautohidefullscreenenabled", defaults, makeConnections);
    cursorAutoHideFullscreenCheckboxCheckStateChanged(ui->cursorAutoHideFullscreenCheckbox->checkState());
    syncDoubleSpinBox(ui->cursorAutoHideFullscreenDelaySpinBox, "cursorautohidefullscreendelay", defaults, makeConnections);
}

void QVOptionsDialog::syncCheckbox(QCheckBox *checkbox, const QString &key, bool defaults, bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getBoolean(key, defaults);
    checkbox->setChecked(val);
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        connect(checkbox, &QCheckBox::checkStateChanged, this, [this, key](Qt::CheckState state) {
            modifySetting(key, static_cast<bool>(state));
        });
    }
}

void QVOptionsDialog::syncRadioButtons(QList<QRadioButton *> buttons, const QString &key, bool defaults, bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getInteger(key, defaults);
    if (auto widget = buttons.value(val))
        widget->setChecked(true);
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        for (int i = 0; i < buttons.length(); i++)
        {
            connect(buttons.value(i), &QRadioButton::clicked, this, [this, key, i] {
                modifySetting(key, i);
            });
        }
    }
}

void QVOptionsDialog::syncComboBox(QComboBox *comboBox, const QString &key, bool defaults, bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getString(key, defaults);
    comboBox->setCurrentIndex(comboBox->findData(val));
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        connect(comboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, key, comboBox](int index) {
            Q_UNUSED(index)
            modifySetting(key, comboBox->currentData());
        });
    }
}

void QVOptionsDialog::syncSpinBox(QSpinBox *spinBox, const QString &key, bool defaults, bool makeConnection)
{
    const auto &settings = qvApp->getSettingsManager();
    if (makeConnection)
    {
        if (const auto range = settings.getSettings().value(key).numericRange)
            spinBox->setRange(static_cast<int>(range->first), static_cast<int>(range->second));
    }

    const auto val = settings.getInteger(key, defaults);
    spinBox->setValue(val);
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        connect(spinBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, key](int i) {
            modifySetting(key, i);
        });
    }
}

void QVOptionsDialog::syncDoubleSpinBox(QDoubleSpinBox *doubleSpinBox, const QString &key, bool defaults, bool makeConnection)
{
    const auto &settings = qvApp->getSettingsManager();
    if (makeConnection)
    {
        if (const auto range = settings.getSettings().value(key).numericRange)
            doubleSpinBox->setRange(range->first, range->second);
    }

    const auto val = settings.getDouble(key, defaults);
    doubleSpinBox->setValue(val);
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        connect(doubleSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, key](double d) {
            modifySetting(key, d);
        });
    }
}

void QVOptionsDialog::syncLineEdit(QLineEdit *lineEdit, const QString &key, bool defaults, bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getString(key, defaults);
    lineEdit->setText(val);
    transientSettings.insert(key, val);

    if (makeConnection)
    {
        connect(lineEdit, &QLineEdit::textEdited, this, [this, key](const QString &text) {
            modifySetting(key, text);
        });
    }
}

void QVOptionsDialog::syncShortcuts(bool defaults)
{
    qvApp->getShortcutManager().updateShortcuts();

    transientShortcuts.clear();
    const auto &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    ui->shortcutsTable->setRowCount(shortcutsList.length());

    for (int i = 0; i < shortcutsList.length(); i++)
    {
        const ShortcutManager::SShortcut &shortcut = shortcutsList.value(i);

        // Add shortcut to transient shortcut list
        if (defaults)
            transientShortcuts.append(shortcut.defaultShortcuts);
        else
            transientShortcuts.append(shortcut.shortcuts);

        // Add shortcut to table widget
        auto *nameItem = new QTableWidgetItem();
        nameItem->setText(shortcut.readableName);
        ui->shortcutsTable->setItem(i, 0, nameItem);

        auto *shortcutsItem = new QTableWidgetItem();
        shortcutsItem->setText(ShortcutManager::stringListToReadableString(
                                   transientShortcuts.value(i)));
        ui->shortcutsTable->setItem(i, 1, shortcutsItem);
    }
    updateShortcutsTable();
}

void QVOptionsDialog::updateShortcutsTable()
{
    for (int i = 0; i < transientShortcuts.length(); i++)
    {
        const QStringList &shortcuts = transientShortcuts.value(i);
        ui->shortcutsTable->item(i, 1)->setText(ShortcutManager::stringListToReadableString(shortcuts));
    }
    updateButtonBox();
}

void QVOptionsDialog::shortcutCellDoubleClicked(int row, int column)
{
    Q_UNUSED(column)
    const auto &shortcut = qvApp->getShortcutManager().getShortcutsList().at(row);
    auto *shortcutDialog = new QVShortcutDialog(
        transientShortcuts.at(row),
        &shortcut.defaultShortcuts,
        [this, row](const QKeySequence &sequence) { return findShortcutConflict(sequence, row, -1); },
        this
    );
    connect(shortcutDialog, &QVShortcutDialog::shortcutsListChanged, this, [this, row](const QStringList &shortcuts) {
        transientShortcuts.replace(row, shortcuts);
        updateShortcutsTable();
    });
    shortcutDialog->open();
}

void QVOptionsDialog::syncFormats(bool defaults)
{
    if (defaults)
        transientDisabledFileExtensions.clear();
    else
        transientDisabledFileExtensions = qvApp->getDisabledFileExtensions();

    const QStringList extensions = Qv::setToSortedList(qvApp->getAllFileExtensionList());

    isLoadingFormats = true;

    ui->formatsTable->setRowCount(extensions.count());

    int row = 0;
    for (const QString &extension : extensions)
    {
        const bool isDisabled = transientDisabledFileExtensions.contains(extension);

        auto *extensionItem = new QTableWidgetItem();
        extensionItem->setText(extension);
        ui->formatsTable->setItem(row, 0, extensionItem);

        auto *enabledItem = new QTableWidgetItem();
        enabledItem->setCheckState(isDisabled ? Qt::Unchecked : Qt::Checked);
        enabledItem->setData(Qt::UserRole, extension);
        ui->formatsTable->setItem(row, 1, enabledItem);

        row++;
    }

    isLoadingFormats = false;
}

void QVOptionsDialog::buttonBoxClicked(QAbstractButton *button)
{
    auto role = ui->buttonBox->buttonRole(button);
    if (role == QDialogButtonBox::AcceptRole || role == QDialogButtonBox::ApplyRole)
    {
        saveSettings();
        if (role == QDialogButtonBox::ApplyRole)
            button->setEnabled(false);
    }
    else if (role == QDialogButtonBox::ResetRole)
    {
        syncSettings(true);
        transientCommands.clear();
        updateCommandsTable();
        syncShortcuts(true);
        syncFormats(true);
    }
}

void QVOptionsDialog::updateButtonBox()
{
    QPushButton *defaultsButton = ui->buttonBox->button(QDialogButtonBox::RestoreDefaults);
    QPushButton *applyButton = ui->buttonBox->button(QDialogButtonBox::Apply);
    bool anyUnsaved = false;
    bool anyNonDefault = false;

    // settings
    const QList<QString> settingKeys = transientSettings.keys();
    for (const auto &key : settingKeys)
    {
        const auto &transientValue = transientSettings.value(key);
        const auto &savedValue = qvApp->getSettingsManager().getSetting(key);
        const auto &defaultValue = qvApp->getSettingsManager().getSetting(key, true);

        anyUnsaved |= transientValue != savedValue;
        anyNonDefault |= transientValue != defaultValue;
    }

    // shortcuts
    const QList<ShortcutManager::SShortcut> &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < transientShortcuts.length(); i++)
    {
        const auto &transientValue = transientShortcuts.value(i);
        QStringList savedValue = shortcutsList.value(i).shortcuts;
        QStringList defaultValue = shortcutsList.value(i).defaultShortcuts;

        anyUnsaved |= transientValue != savedValue;
        anyNonDefault |= transientValue != defaultValue;
    }

    anyUnsaved |= transientCommands != qvApp->getSettingsManager().getSetting(CustomCommand::settingKey).toList();
    anyNonDefault |= !transientCommands.isEmpty();

    // formats
    anyUnsaved |= transientDisabledFileExtensions != qvApp->getDisabledFileExtensions();
    anyNonDefault |= !transientDisabledFileExtensions.isEmpty();

    applyButton->setEnabled(anyUnsaved);
    defaultsButton->setEnabled(anyNonDefault);
}

void QVOptionsDialog::bgColorButtonClicked()
{
    auto *colorDialog = new QColorDialog(ui->bgColorButton->text(), this);
    colorDialog->setWindowModality(Qt::WindowModal);
    connect(colorDialog, &QDialog::accepted, colorDialog, [this, colorDialog] {
        auto selectedColor = colorDialog->currentColor();

        if (!selectedColor.isValid())
            return;

        modifySetting("bgcolor", selectedColor.name());
        ui->bgColorButton->setText(selectedColor.name());
        updateBgColorButton();
        colorDialog->deleteLater();
    });
    colorDialog->open();
}

void QVOptionsDialog::updateBgColorButton()
{
    QPixmap newPixmap = QPixmap(32, 32);
    newPixmap.fill(ui->bgColorButton->text());
    ui->bgColorButton->setIcon(QIcon(newPixmap));
}

void QVOptionsDialog::bgColorCheckboxCheckStateChanged(Qt::CheckState state)
{
    ui->bgColorButton->setEnabled(static_cast<bool>(state));
}

void QVOptionsDialog::restartNotifyForCheckbox(const QString &key, const Qt::CheckState state)
{
    const bool savedValue = qvApp->getSettingsManager().getBoolean(key);
    if (static_cast<bool>(state) != savedValue)
        QMessageBox::information(this, tr("Restart Required"), tr("You must restart qView for the setting change to take effect."));
}

void QVOptionsDialog::titlebarComboBoxCurrentIndexChanged(int index)
{
    const auto value = static_cast<Qv::TitleBarText>(ui->titlebarComboBox->itemData(index).toInt());
    ui->customTitlebarLineEdit->setEnabled(value == Qv::TitleBarText::Custom);
}

void QVOptionsDialog::smoothScalingComboBoxCurrentIndexChanged(int index)
{
    const auto value = static_cast<Qv::SmoothScalingMode>(ui->smoothScalingComboBox->itemData(index).toInt());
    ui->scalingTwoCheckbox->setEnabled(value == Qv::SmoothScalingMode::Expensive);
    ui->smoothScalingLimitCheckbox->setEnabled(value != Qv::SmoothScalingMode::Disabled);
    smoothScalingLimitCheckboxCheckStateChanged(ui->smoothScalingLimitCheckbox->checkState());
}

void QVOptionsDialog::smoothScalingLimitCheckboxCheckStateChanged(Qt::CheckState state)
{
    const bool selfEnabled = ui->smoothScalingLimitCheckbox->isEnabled();
    ui->smoothScalingLimitSpinBox->setEnabled(selfEnabled && static_cast<bool>(state));
}

void QVOptionsDialog::fitZoomLimitCheckboxCheckStateChanged(Qt::CheckState state)
{
    ui->fitZoomLimitSpinBox->setEnabled(static_cast<bool>(state));
}

void QVOptionsDialog::constrainImagePositionCheckboxCheckStateChanged(Qt::CheckState state)
{
    ui->constrainCentersSmallImageCheckbox->setEnabled(static_cast<bool>(state));
}

void QVOptionsDialog::cursorAutoHideFullscreenCheckboxCheckStateChanged(Qt::CheckState state)
{
    ui->cursorAutoHideFullscreenDelaySpinBox->setEnabled(static_cast<bool>(state));
}

void QVOptionsDialog::customizePalette()
{
    const QString currentStyle = qApp->style()->objectName();
    const QPalette appPalette = QApplication::palette();
    if (currentStyle.compare("fusion", Qt::CaseInsensitive) == 0 ||
        currentStyle.compare("macos", Qt::CaseInsensitive) == 0)
    {
        const QColor textColor = appPalette.color(QPalette::WindowText);
        QPalette palette = ui->categoryList->palette();
        palette.setColor(QPalette::HighlightedText, textColor);
        palette.setColor(QPalette::Highlight, Qv::getPerceivedBrightness(textColor) > 0.5 ? QColor(0, 65, 127) : QColor(75, 166, 255));
        ui->categoryList->setPalette(palette);
    }
}

void QVOptionsDialog::populateCategories(int selectedRow)
{
    const int iconSize = 24;
    const int listRightPadding = 3;
    const auto addItem = [&](const Qv::MaterialIcon iconName, const QString &text) {
        ui->categoryList->addItem(new QListWidgetItem(qvApp->iconFromFont(iconName), text));
    };
    ui->categoryList->setIconSize(QSize(iconSize, iconSize));
    ui->categoryList->setFont(QApplication::font());
    ui->categoryList->clear();
    addItem(Qv::MaterialIcon::WebAsset, tr("Window"));
    addItem(Qv::MaterialIcon::Image, tr("Image"));
    addItem(Qv::MaterialIcon::Tune, tr("Miscellaneous"));
    addItem(Qv::MaterialIcon::Keyboard, tr("Shortcuts"));
    addItem(Qv::MaterialIcon::Mouse, tr("Mouse"));
    addItem(Qv::MaterialIcon::Extension, tr("Formats"));
    addItem(Qv::MaterialIcon::Terminal, tr("Commands"));
    ui->categoryList->setCurrentRow(selectedRow);
    ui->categoryList->setFixedWidth(ui->categoryList->sizeHintForColumn(0) + ui->categoryList->frameWidth() + listRightPadding);
}

void QVOptionsDialog::populateLanguages()
{
    ui->langComboBox->clear();

    ui->langComboBox->addItem(tr("System Language"), "system");

    // Put english at the top seperately because it has no file
    ui->langComboBox->addItem("English (en)", "en");

    const auto entries = QDir(":/i18n/").entryList();
    for (auto entry : entries)
    {
        entry.remove(0, 6);
        entry.remove(entry.length()-3, 3);
        QLocale locale(entry);

        const QString langString = locale.nativeLanguageName() + " (" + entry + ")";

        ui->langComboBox->addItem(langString, entry);
    }
}

void QVOptionsDialog::languageComboBoxCurrentIndexChanged(int index)
{
    Q_UNUSED(index)
    if (!isInitialLoad && !languageRestartMessageShown)
    {
        QMessageBox::information(this, tr("Restart Required"), tr("You must restart qView for the language change to take effect."));
        languageRestartMessageShown = true;
    }
}

void QVOptionsDialog::formatsItemChanged(QTableWidgetItem *item)
{
    if (isLoadingFormats)
        return;

    const QString extension = item->data(Qt::UserRole).toString();
    if (item->checkState() == Qt::Unchecked)
        transientDisabledFileExtensions.insert(extension);
    else
        transientDisabledFileExtensions.remove(extension);

    updateButtonBox();
}

void QVOptionsDialog::middleButtonModeChanged()
{
    const bool isClick = ui->middleButtonModeClickRadioButton->isChecked();
    const bool isDrag = ui->middleButtonModeDragRadioButton->isChecked();
    ui->middleClickLabel->setVisible(isClick);
    ui->middleClickComboBox->setVisible(isClick);
    ui->altMiddleClickLabel->setVisible(isClick);
    ui->altMiddleClickComboBox->setVisible(isClick);
    ui->middleDragLabel->setVisible(isDrag);
    ui->middleDragComboBox->setVisible(isDrag);
    ui->altMiddleDragLabel->setVisible(isDrag);
    ui->altMiddleDragComboBox->setVisible(isDrag);
}

const Ui::ComboBoxItems<Qv::AfterDelete> QVOptionsDialog::mapAfterDelete() {
    return {
        { Qv::AfterDelete::MoveBack, tr("Move Back") },
        { Qv::AfterDelete::DoNothing, tr("Do Nothing") },
        { Qv::AfterDelete::MoveForward, tr("Move Forward") }
    };
}

const Ui::ComboBoxItems<Qv::AfterMatchingSize> QVOptionsDialog::mapAfterMatchingSize() {
    return {
        { Qv::AfterMatchingSize::AvoidRepositioning, tr("Avoid repositioning") },
        { Qv::AfterMatchingSize::CenterOnPrevious, tr("Center relative to previous image") },
        { Qv::AfterMatchingSize::CenterOnScreen, tr("Center relative to screen") }
    };
}

const Ui::ComboBoxItems<Qv::CalculatedZoomMode> QVOptionsDialog::mapCalculatedZoomMode() {
    return {
        { Qv::CalculatedZoomMode::ZoomToFit, tr("Zoom to Fit") },
        { Qv::CalculatedZoomMode::FillWindow, tr("Fill Window") },
        { Qv::CalculatedZoomMode::OriginalSize, tr("Original Size") }
    };
}

const Ui::ComboBoxItems<Qv::ColorSpaceConversion> QVOptionsDialog::mapColorSpaceConversion() {
    return {
        { Qv::ColorSpaceConversion::Disabled, tr("Disabled") },
        { Qv::ColorSpaceConversion::AutoDetect, tr("Auto-detect") },
        { Qv::ColorSpaceConversion::SRgb, tr("sRGB") },
        { Qv::ColorSpaceConversion::DisplayP3, tr("Display P3") }
    };
}

const Ui::ComboBoxItems<Qv::PreloadMode> QVOptionsDialog::mapPreloadMode() {
    return {
        { Qv::PreloadMode::Disabled, tr("Disabled") },
        { Qv::PreloadMode::Adjacent, tr("Adjacent") },
        { Qv::PreloadMode::Extended, tr("Extended") }
    };
}

const Ui::ComboBoxItems<Qv::SlideshowDirection> QVOptionsDialog::mapSlideshowDirection() {
    return {
        { Qv::SlideshowDirection::Forward, tr("Forward") },
        { Qv::SlideshowDirection::Backward, tr("Backward") },
        { Qv::SlideshowDirection::Random, tr("Random") }
    };
}

const Ui::ComboBoxItems<Qv::SmoothScalingMode> QVOptionsDialog::mapSmoothScalingMode() {
    return {
        { Qv::SmoothScalingMode::Disabled, tr("Disabled") },
        { Qv::SmoothScalingMode::Bilinear, tr("Bilinear") },
        { Qv::SmoothScalingMode::Expensive, tr("Expensive") }
    };
}

const Ui::ComboBoxItems<Qv::SortMode> QVOptionsDialog::mapSortMode() {
    return {
        { Qv::SortMode::Name, tr("Name") },
        { Qv::SortMode::DateModified, tr("Date Modified") },
        { Qv::SortMode::DateCreated, tr("Date Created") },
        { Qv::SortMode::Size, tr("Size") },
        { Qv::SortMode::Type, tr("Type") },
        { Qv::SortMode::Random, tr("Random") }
    };
}

const Ui::ComboBoxItems<Qv::TitleBarText> QVOptionsDialog::mapTitleBarText() {
    return {
        { Qv::TitleBarText::Basic, tr("Basic") },
        { Qv::TitleBarText::Minimal, tr("Minimal") },
        { Qv::TitleBarText::Practical, tr("Practical") },
        { Qv::TitleBarText::Verbose, tr("Verbose") },
        { Qv::TitleBarText::Custom, tr("Custom") }
    };
}

const Ui::ComboBoxItems<Qv::WindowResizeMode> QVOptionsDialog::mapWindowResizeMode() {
    return {
        { Qv::WindowResizeMode::Never, tr("Never") },
        { Qv::WindowResizeMode::WhenLaunching, tr("When launching") },
        { Qv::WindowResizeMode::WhenOpeningImages, tr("When opening images") }
    };
}

const Ui::ComboBoxItems<Qv::ViewportClickAction> QVOptionsDialog::mapViewportClickAction() {
    return {
        { Qv::ViewportClickAction::None, tr("None") },
        { Qv::ViewportClickAction::ZoomToFit, tr("Zoom to Fit") },
        { Qv::ViewportClickAction::FillWindow, tr("Fill Window") },
        { Qv::ViewportClickAction::OriginalSize, tr("Original Size") },
        { Qv::ViewportClickAction::CenterImage, tr("Center Image") },
        { Qv::ViewportClickAction::ToggleFullScreen, tr("Toggle Full Screen") },
        { Qv::ViewportClickAction::ToggleTitlebarHidden, tr("Toggle Titlebar Hidden") }
    };
}

const Ui::ComboBoxItems<Qv::ViewportDragAction> QVOptionsDialog::mapViewportDragAction() {
    return {
        { Qv::ViewportDragAction::None, tr("None") },
        { Qv::ViewportDragAction::Pan, tr("Pan") },
        { Qv::ViewportDragAction::MoveWindow, tr("Move Window") }
    };
}

const Ui::ComboBoxItems<Qv::ViewportScrollAction> QVOptionsDialog::mapViewportScrollAction() {
    return {
        { Qv::ViewportScrollAction::None, tr("None") },
        { Qv::ViewportScrollAction::Zoom, tr("Zoom") },
        { Qv::ViewportScrollAction::Navigate, tr("Navigate") },
        { Qv::ViewportScrollAction::Pan, tr("Pan") }
    };
}

template <typename TEnum>
static void populateComboBox(QComboBox *comboBox, const Ui::ComboBoxItems<TEnum> &items)
{
    comboBox->clear();
    for (const auto &item : items)
    {
        comboBox->addItem(item.second, static_cast<int>(item.first));
    }
}

void QVOptionsDialog::populateComboBoxes()
{
    populateComboBox(ui->titlebarComboBox, mapTitleBarText());

    populateComboBox(ui->windowResizeComboBox, mapWindowResizeMode());

    populateComboBox(ui->afterMatchingSizeComboBox, mapAfterMatchingSize());

    populateComboBox(ui->smoothScalingComboBox, mapSmoothScalingMode());

    populateComboBox(ui->zoomDefaultComboBox, mapCalculatedZoomMode());

    populateComboBox(ui->colorSpaceConversionComboBox, mapColorSpaceConversion());

    populateComboBox(ui->sortComboBox, mapSortMode());

    populateComboBox(ui->preloadingComboBox, mapPreloadMode());

    populateComboBox(ui->slideshowDirectionComboBox, mapSlideshowDirection());

    populateComboBox(ui->afterDeletionComboBox, mapAfterDelete());

    populateComboBox(ui->doubleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->altDoubleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->middleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->altMiddleClickComboBox, mapViewportClickAction());

    populateComboBox(ui->dragComboBox, mapViewportDragAction());
    populateComboBox(ui->altDragComboBox, mapViewportDragAction());
    populateComboBox(ui->middleDragComboBox, mapViewportDragAction());
    populateComboBox(ui->altMiddleDragComboBox, mapViewportDragAction());

    populateComboBox(ui->verticalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->horizontalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->altVerticalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->altHorizontalScrollComboBox, mapViewportScrollAction());
}

void QVOptionsDialog::setupCommandsPage()
{
    auto *page = new QWidget(ui->stackedWidget);
    auto *layout = new QVBoxLayout(page);
    commandsTable = createCommandsTable(page);
    commandsTable->setHorizontalHeaderLabels({tr("Name"), tr("Program"), tr("Arguments"), tr("Shortcuts")});
    commandsTable->verticalHeader()->hide();
    commandsTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    commandsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    commandsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    commandsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    commandsTable->setWordWrap(false);
    layout->addWidget(commandsTable);

    auto *buttons = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add"), page);
    auto *edit = new QPushButton(tr("Edit"), page);
    auto *remove = new QPushButton(tr("Remove"), page);
    auto *up = new QPushButton(tr("Move Up"), page);
    auto *down = new QPushButton(tr("Move Down"), page);
    for (auto *button : {add, edit, remove, up, down})
        buttons->addWidget(button);
    buttons->addStretch();
    layout->addLayout(buttons);

    const auto updateButtons = [this, edit, remove, up, down] {
        const int row = commandsTable->currentRow();
        const bool selected = row >= 0 && !commandsTable->selectedItems().isEmpty();
        edit->setEnabled(selected);
        remove->setEnabled(selected);
        up->setEnabled(selected && row > 0);
        down->setEnabled(selected && row + 1 < commandsTable->rowCount());
    };

    connect(commandsTable, &QTableWidget::itemSelectionChanged, this, updateButtons);
    connect(commandsTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { editCommand(row); });
    connect(add, &QPushButton::clicked, this, [this] { editCommand(-1); });
    connect(edit, &QPushButton::clicked, this, [this] { editCommand(commandsTable->currentRow()); });
    connect(remove, &QPushButton::clicked, this, &QVOptionsDialog::removeCommand);
    connect(up, &QPushButton::clicked, this, [this] { moveCommand(-1); });
    connect(down, &QPushButton::clicked, this, [this] { moveCommand(1); });

    ui->stackedWidget->addWidget(page);
    transientCommands = qvApp->getSettingsManager().getSetting(CustomCommand::settingKey).toList();
    updateCommandsTable();
    updateButtons();
}

void QVOptionsDialog::updateCommandsTable(int selectedRow)
{
    commandsTable->clearContents();
    commandsTable->setRowCount(transientCommands.size());
    for (int row = 0; row < transientCommands.size(); ++row)
    {
        const auto command = CustomCommand::fromVariant(transientCommands.at(row));
        const QStringList fields = {
            command.name,
            command.program,
            command.arguments,
            ShortcutManager::stringListToReadableString(command.shortcuts)
        };
        for (int column = 0; column < fields.size(); ++column)
        {
            auto *item = new QTableWidgetItem(fields.at(column));
            item->setToolTip(fields.at(column));
            commandsTable->setItem(row, column, item);
        }
    }
    if (selectedRow >= 0)
        commandsTable->selectRow(selectedRow);
    updateButtonBox();
}

void QVOptionsDialog::editCommand(int row)
{
    auto command = CustomCommand::fromVariant(transientCommands.value(row));
    QDialog dialog(this);
    dialog.setWindowTitle(row < 0 ? tr("Add Command") : tr("Edit Command"));
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    auto *layout = new QVBoxLayout(&dialog);
    const auto addGroup = [&dialog, layout](const QString &title, int stretch = 0) {
        auto *box = new QGroupBox(title, &dialog);
        auto *groupLayout = new QVBoxLayout(box);
        layout->addWidget(box, stretch);
        return groupLayout;
    };

    auto *name = new QLineEdit(command.name, &dialog);
    addGroup(tr("Name"))->addWidget(name);

    auto *programRow = new QHBoxLayout;
    auto *program = new QLineEdit(command.program, &dialog);
    auto *browse = new QPushButton(tr("Browse..."), &dialog);
    browse->setAutoDefault(false);
    programRow->addWidget(program, 1);
    programRow->addWidget(browse);
    addGroup(tr("Program"))->addLayout(programRow);

    auto *arguments = new QPlainTextEdit(&dialog);
    arguments->setPlainText(row < 0 ? QString(CustomCommand::filePathPlaceholder) : command.arguments);
    arguments->setTabChangesFocus(true);
    arguments->setMinimumHeight(arguments->fontMetrics().lineSpacing() * 5 + 12);
    auto *argumentsGroup = addGroup(tr("Arguments"), 1);
    auto *argumentsBox = qobject_cast<QGroupBox *>(argumentsGroup->parentWidget());
    argumentsGroup->addWidget(arguments, 1);

    connect(browse, &QPushButton::clicked, &dialog, [&dialog, program, arguments] {
        const auto currentProgram = program->text().trimmed();
        const auto existingArguments = arguments->toPlainText();
        const bool isScriptFile = currentProgram == CustomCommand::scriptFileProgram;
        const auto initialPath =
            isScriptFile ? existingArguments :
            currentProgram == CustomCommand::scriptTextProgram ? QString() :
            currentProgram;
        const auto path = QFileDialog::getOpenFileName(&dialog, tr("Choose Program or Script"), initialPath);
        if (path.isEmpty())
            return;

        if (QFileInfo(path).suffix().compare(CustomCommand::scriptFileSuffix, Qt::CaseInsensitive) == 0)
        {
            const auto currentArguments = existingArguments.trimmed();
            const bool replacesArguments = !isScriptFile && !currentArguments.isEmpty() &&
                currentArguments != CustomCommand::filePathPlaceholder;
            if (replacesArguments && QMessageBox::question(
                &dialog,
                tr("Use Script File"),
                tr("Use the selected script file and replace the current command arguments?"),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No
            ) != QMessageBox::Yes)
                return;

            program->setText(CustomCommand::scriptFileProgram);
            arguments->setPlainText(QDir::toNativeSeparators(path));
            return;
        }

#ifdef Q_OS_MACOS
        const auto bundlePath = QDir::cleanPath(path);
        if (bundlePath.endsWith(".app", Qt::CaseInsensitive) && QFileInfo(bundlePath).isDir())
        {
            const QString openProgram = "/usr/bin/open";
            auto bundleArguments = existingArguments;
            const auto quotedBundle = QStringLiteral("\"%1\"").arg(QString(bundlePath).replace("\"", "\"\"\""));

            // Replace only the leading quoted -a value used by Browse.
            static const QRegularExpression appOption(QStringLiteral(R"re(^\s*-a\s+("(?:[^"]|""")*")(?=\s|$))re"));
            const auto match = appOption.match(bundleArguments);
            if (program->text().trimmed() == openProgram && match.hasMatch())
            {
                bundleArguments.replace(match.capturedStart(1), match.capturedLength(1), quotedBundle);
                arguments->setPlainText(bundleArguments);
                return;
            }

            const auto existingTokens = QProcess::splitCommand(existingArguments);
            const bool replacesArguments = !existingTokens.isEmpty() &&
                existingTokens != QStringList{CustomCommand::filePathPlaceholder};
            if (replacesArguments && QMessageBox::question(
                &dialog,
                tr("Open Application Bundle"),
                tr("Application bundles cannot be run directly. Use /usr/bin/open to launch this app and replace the existing arguments?"),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No
            ) != QMessageBox::Yes)
                return;

            QString openArguments = QStringLiteral("-a %1").arg(quotedBundle);
            if (existingArguments.contains(CustomCommand::filePathPlaceholder))
            {
                openArguments += ' ';
                openArguments += CustomCommand::filePathPlaceholder;
            }

            program->setText(openProgram);
            arguments->setPlainText(openArguments);
            return;
        }
#endif

        program->setText(QDir::toNativeSeparators(path));
    });

    auto *insertPlaceholder = new QPushButton(tr("Insert Placeholder"), &dialog);
    insertPlaceholder->setAutoDefault(false);
    auto *placeholders = new QMenu(insertPlaceholder);
    insertPlaceholder->setMenu(placeholders);
    argumentsGroup->addWidget(insertPlaceholder, 0, Qt::AlignRight);
    auto *highlighter = createScriptHighlighter(arguments);
    const auto updateArgumentsEditor = [program, arguments, argumentsBox, insertPlaceholder, highlighter, row] {
        const auto currentProgram = program->text().trimmed();
        const bool isScriptText = currentProgram == CustomCommand::scriptTextProgram;
        const bool isScriptFile = currentProgram == CustomCommand::scriptFileProgram;
        const bool isScript = isScriptText || isScriptFile;
        arguments->setLineWrapMode(isScriptText ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
        argumentsBox->setTitle(isScriptText ? tr("Script") : isScriptFile ? tr("Script File") : tr("Arguments"));
        insertPlaceholder->setEnabled(!isScript);
        auto *highlightedDocument = isScriptText ? arguments->document() : nullptr;
        if (highlighter->document() != highlightedDocument)
            highlighter->setDocument(highlightedDocument);
        if (isScript && row < 0 && arguments->toPlainText() == CustomCommand::filePathPlaceholder)
            arguments->clear();
    };
    connect(program, &QLineEdit::textChanged, &dialog, updateArgumentsEditor);
    updateArgumentsEditor();
    connect(placeholders->addAction(tr("File Path")), &QAction::triggered, &dialog, [arguments] {
        arguments->insertPlainText(CustomCommand::filePathPlaceholder);
        arguments->setFocus();
    });

    auto *shortcutRow = new QHBoxLayout;
    auto *shortcuts = new QLineEdit(ShortcutManager::stringListToReadableString(command.shortcuts), &dialog);
    shortcuts->setReadOnly(true);
    auto *editShortcuts = new QPushButton(tr("Edit"), &dialog);
    editShortcuts->setAutoDefault(false);
    shortcutRow->addWidget(shortcuts, 1);
    shortcutRow->addWidget(editShortcuts);
    addGroup(tr("Shortcuts"))->addLayout(shortcutRow);
    connect(editShortcuts, &QPushButton::clicked, &dialog, [this, &dialog, &command, shortcuts, row] {
        auto *editor = new QVShortcutDialog(
            command.shortcuts,
            nullptr,
            [this, row](const QKeySequence &sequence) { return findShortcutConflict(sequence, -1, row); },
            &dialog
        );
        connect(editor, &QVShortcutDialog::shortcutsListChanged, &dialog, [&command, shortcuts](const QStringList &values) {
            command.shortcuts = values;
            shortcuts->setText(ShortcutManager::stringListToReadableString(values));
        });
        editor->open();
    });

    auto *confirm = new QCheckBox(tr("Prompt for confirmation before running"), &dialog);
    confirm->setChecked(command.confirm);
    addGroup(tr("Options"))->addWidget(confirm);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto validate = [name, program, buttons] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!name->text().trimmed().isEmpty() && !program->text().trimmed().isEmpty());
    };
    connect(name, &QLineEdit::textChanged, &dialog, validate);
    connect(program, &QLineEdit::textChanged, &dialog, validate);
    validate();
    dialog.resize(550, dialog.minimumSizeHint().height());
    QSettings settings;
    restoreDialogSize(dialog, settings.value("commandeditorsize").toSize());

    const auto result = dialog.exec();
    settings.setValue("commandeditorsize", dialog.size());
    if (result != QDialog::Accepted)
        return;

    command.name = name->text().trimmed();
    command.program = program->text().trimmed();
    const bool isScript =
        command.program == CustomCommand::scriptTextProgram ||
        command.program == CustomCommand::scriptFileProgram;
    command.arguments = isScript ?
        arguments->document()->toRawText().replace(QChar::ParagraphSeparator, '\n') :
        arguments->toPlainText();
    command.confirm = confirm->isChecked();
    if (row < 0)
    {
        row = transientCommands.size();
        transientCommands.append(command.toVariant());
    }
    else
        transientCommands.replace(row, command.toVariant());
    updateCommandsTable(row);
}

void QVOptionsDialog::removeCommand()
{
    const int row = commandsTable->currentRow();
    const auto command = CustomCommand::fromVariant(transientCommands.at(row));
    if (QMessageBox::question(
        this,
        tr("Remove Command"),
        tr("Remove \"%1\"?").arg(command.name),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No
    ) != QMessageBox::Yes)
        return;

    transientCommands.removeAt(row);
    updateCommandsTable(qMin(row, static_cast<int>(transientCommands.size()) - 1));
}

void QVOptionsDialog::moveCommand(int offset)
{
    const int row = commandsTable->currentRow();
    transientCommands.move(row, row + offset);
    updateCommandsTable(row + offset);
}

QString QVOptionsDialog::findShortcutConflict(const QKeySequence &sequence, int exemptAction, int exemptCommand) const
{
    const auto &actions = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < transientShortcuts.size(); ++i)
    {
        if (i != exemptAction && ShortcutManager::stringListToKeySequenceList(transientShortcuts.at(i)).contains(sequence))
            return actions.at(i).readableName;
    }
    for (int i = 0; i < transientCommands.size(); ++i)
    {
        const auto command = CustomCommand::fromVariant(transientCommands.at(i));
        if (i != exemptCommand && ShortcutManager::stringListToKeySequenceList(command.shortcuts).contains(sequence))
            return command.name;
    }
    return {};
}

namespace
{
class CommandsTable : public QTableWidget
{
public:
    using QTableWidget::QTableWidget;

protected:
    void showEvent(QShowEvent *event) override
    {
        QTableWidget::showEvent(event);
        if (!columnsInitialized)
        {
            // Size to the visible viewport once, keeping the interactive resize mode.
            horizontalHeader()->resizeSections(QHeaderView::Stretch);
            columnsInitialized = true;
        }
    }

private:
    bool columnsInitialized = false;
};

QTableWidget *createCommandsTable(QWidget *parent)
{
    return new CommandsTable(0, 4, parent);
}

class ScriptHighlighter : public QSyntaxHighlighter
{
public:
    explicit ScriptHighlighter(QPlainTextEdit *editor)
        : QSyntaxHighlighter(editor), editor(editor)
    {
        editor->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::PaletteChange)
            rehighlight();
        return QSyntaxHighlighter::eventFilter(object, event);
    }

    void highlightBlock(const QString &text) override
    {
        // Match strings as a unit so an escaped quote or # cannot end one.
        static const QRegularExpression tokens(QStringLiteral(
            R"re((?<comment>#.*)|)re"
            R"re((?<string>"(?:[^"\\]|\\.)*(?:"|\\?$))|)re"
            R"re((?<continuation>^[ \t]*\.\.\.(?=[ \t]))|)re"
            R"re((?<number>(?:0[xX][0-9A-Fa-f]+|[0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)(?![a-zA-Z0-9_]))|)re"
            R"re((?<property>@[a-zA-Z_][a-zA-Z0-9_]*)|)re"
            R"re((?<word>[a-zA-Z_][a-zA-Z0-9_]*))re"
        ));
        const auto palette = editor->palette();
        const bool dark = palette.color(QPalette::Base).lightness() < 128;
        auto matches = tokens.globalMatch(text);
        while (matches.hasNext())
        {
            const auto match = matches.next();
            QColor color;
            if (match.capturedStart("comment") >= 0)
                color = dark ? QColor("#a3a3a3") : QColor("#666666");
            else if (match.capturedStart("string") >= 0)
                color = dark ? QColor("#a7d58b") : QColor("#327329");
            else if (match.capturedStart("number") >= 0)
                color = dark ? QColor("#efbd85") : QColor("#9c4900");
            else if (match.capturedStart("property") >= 0)
                color = dark ? QColor("#82cfd5") : QColor("#246673");
            else if (match.capturedStart("continuation") >= 0 || SimpScript::isKeyword(match.captured("word")))
                color = dark ? QColor("#a7baff") : QColor("#454bae");

            if (color.isValid())
                setFormat(match.capturedStart(), match.capturedLength(), color);
        }
    }

private:
    QPlainTextEdit *editor;
};

QSyntaxHighlighter *createScriptHighlighter(QPlainTextEdit *editor)
{
    return new ScriptHighlighter(editor);
}
}
