#include "mainwindow.h"
#include "customcommand.h"
#include "ui_mainwindow.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "qvwin32functions.h"
#include "qvrenamedialog.h"
#include "qvmenu.h"
#include "qvmovie.h"
#include "qvscriptrunner.h"

#include <QFileDialog>
#include <QMessageBox>
#include <QString>
#include <QGraphicsPixmapItem>
#include <QPixmap>
#include <QClipboard>
#include <QCoreApplication>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QPointer>
#include <QDesktopServices>
#include <QContextMenuEvent>
#include <QImageReader>
#include <QImageWriter>
#include <QSettings>
#include <QStyle>
#include <QIcon>
#include <QScreen>
#include <QCursor>
#include <QInputDialog>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QMenu>
#include <QWindow>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTemporaryFile>
#include <QLabel>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QTextLayout>
#include <QTimer>

#include <deque>

#include <memory>

namespace
{
QString temporaryImageFileTemplate()
{
    return QDir::tempPath() + "/" + qvApp->applicationName() + "-XXXXXX";
}

struct UrlDownload : QTemporaryFile
{
    QString writeError;
};

class TitlebarBubble : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().brush(QPalette::Base));
        painter.drawRoundedRect(rect(), 8, 8);
        painter.end();

        QLabel::paintEvent(event);
    }
};
}

class StatusMessageOverlay : public QWidget
{
public:
    explicit StatusMessageOverlay(QWidget *viewport)
        : QWidget(viewport->parentWidget()), viewport(viewport)
    {
        setObjectName("statusMessageOverlay");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        hide();

        auto *opacityEffect = new QGraphicsOpacityEffect(this);
        opacityEffect->setOpacity(0.75);
        setGraphicsEffect(opacityEffect);

        // A sibling stays fixed when the scroll area moves the viewport contents.
        viewport->installEventFilter(this);
        clock.start();
        expiryTimer.setSingleShot(true);
        expiryTimer.setTimerType(Qt::PreciseTimer);
        connect(&expiryTimer, &QTimer::timeout, this, [this] { expireMessages(); });
    }

    void appendMessage(const QString &text)
    {
        constexpr int maxCount = 100;
        constexpr int maxLength = 4096;
        if (text.isEmpty())
            return;

        QString boundedText = text;
        if (text.size() > maxLength)
        {
            auto start = text.size() - maxLength;
            if (text.at(start).isLowSurrogate() && text.at(start - 1).isHighSurrogate())
                ++start;
            boundedText = text.mid(start);
        }
        if (messages.size() >= maxCount)
            messages.pop_front();
        messages.push_back({boundedText, clock.elapsed() + 3000});
        expireMessages();
        setGeometry(viewport->geometry());
        raise();
        show();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Move)
            setGeometry(viewport->geometry());
        return QWidget::eventFilter(object, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        constexpr int margin = 12;
        constexpr int horizontalPadding = 5;
        constexpr int verticalPadding = 2;
        const int lineWidth = width() - 2 * (margin + horizontalPadding);
        if (lineWidth <= 0)
            return;

        QPainter painter(this);
        painter.setPen(Qt::white);
        const int top = height() / 2;
        qreal bottom = height() - margin;
        for (auto message = messages.crbegin(); message != messages.crend(); ++message)
        {
            QString text = message->text;
            text.replace("\r\n", "\n").replace('\r', '\n').replace('\n', QChar::LineSeparator);
            QTextLayout layout(text, font(), this);
            QTextOption option;
            option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(option);
            layout.beginLayout();
            qreal messageHeight = 0;
            for (auto line = layout.createLine(); line.isValid(); line = layout.createLine())
            {
                line.setLineWidth(lineWidth);
                messageHeight += line.height() + 2 * verticalPadding;
            }
            layout.endLayout();

            // Keep older messages whole. For an oversized newest message, show its last lines.
            if (message != messages.crbegin() && bottom - messageHeight < top)
                break;
            for (int index = layout.lineCount(); index > 0; --index)
            {
                const auto line = layout.lineAt(index - 1);
                const auto lineHeight = line.height() + 2 * verticalPadding;
                if (bottom - lineHeight < top)
                    return;
                bottom -= lineHeight;
                painter.fillRect(QRectF(margin, bottom, line.naturalTextWidth() + 2 * horizontalPadding, lineHeight), Qt::black);
                line.draw(&painter, QPointF(margin + horizontalPadding, bottom + verticalPadding));
            }
        }
    }

private:
    void expireMessages()
    {
        const auto now = clock.elapsed();
        while (!messages.empty() && messages.front().expiresAt <= now)
            messages.pop_front();

        if (messages.empty())
            hide();
        else
        {
            expiryTimer.start(static_cast<int>(messages.front().expiresAt - now));
            update();
        }
    }

    struct Message
    {
        QString text;
        qint64 expiresAt;
    };

    QWidget *viewport;
    QElapsedTimer clock;
    QTimer expiryTimer;
    std::deque<Message> messages;
};

MainWindow::MainWindow(QWidget *parent, const QJsonObject &windowSessionState) :
    QMainWindow(parent),
    ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);

#ifdef COCOA_LOADED
    // Allow the titlebar to overlap widgets with full size content view
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    centralWidget()->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#endif

    sessionStateToLoad = windowSessionState;
    lastActivated.start();

    graphicsView = new QVGraphicsView(this);
    centralWidget()->layout()->addWidget(graphicsView);

    statusMessageOverlay = new StatusMessageOverlay(graphicsView->viewport());

    titlebarBubble = new TitlebarBubble(graphicsView);
    titlebarBubble->move(12, 4);
    titlebarBubble->setContentsMargins(8, 4, 8, 4);
    titlebarBubble->setForegroundRole(QPalette::Text);
    titlebarBubble->setAttribute(Qt::WA_TransparentForMouseEvents);
    titlebarBubbleOpacityEffect = new QGraphicsOpacityEffect(titlebarBubble);
    titlebarBubble->setGraphicsEffect(titlebarBubbleOpacityEffect);
    titlebarBubble->hide();

    titlebarBubbleHideTimer = new QTimer(this);
    titlebarBubbleHideTimer->setSingleShot(true);
    titlebarBubbleHideTimer->setInterval(3000);

    titlebarBubbleHideAnimation = new QPropertyAnimation(titlebarBubbleOpacityEffect, "opacity", this);
    titlebarBubbleHideAnimation->setDuration(250);
    titlebarBubbleHideAnimation->setStartValue(0.5);
    titlebarBubbleHideAnimation->setEndValue(0.0);

    connect(titlebarBubbleHideTimer, &QTimer::timeout, titlebarBubbleHideAnimation, [this]() {
        titlebarBubbleHideAnimation->start();
    });
    connect(titlebarBubbleHideAnimation, &QPropertyAnimation::finished, titlebarBubble, &QLabel::hide);

    // Hide fullscreen label by default
    ui->fullscreenLabel->hide();

    // Connect graphicsview signals
    connect(graphicsView, &QVGraphicsView::fileChanged, this, &MainWindow::fileChanged);
    connect(&graphicsView->getLoadedMovie(), &QVMovie::frameChanged, this, [this](const int frameNumber) {
        if (info->isVisible())
            info->setFrameInfo(graphicsView->getLoadedMovie().frameCount(), frameNumber);
    });
    connect(graphicsView, &QVGraphicsView::zoomLevelChanged, this, &MainWindow::zoomLevelChanged);
    connect(graphicsView, &QVGraphicsView::calculatedZoomModeChanged, this, &MainWindow::syncCalculatedZoomMode);
    connect(graphicsView, &QVGraphicsView::stickyZoomChanged, this, &MainWindow::syncStickyZoom);
    connect(graphicsView, &QVGraphicsView::sortParametersChanged, this, &MainWindow::syncSortParameters);
    connect(graphicsView, &QVGraphicsView::cancelSlideshow, this, &MainWindow::cancelSlideshow);

    // Initialize escape shortcut
    escShortcut = new QShortcut(Qt::Key_Escape, this);
    connect(escShortcut, &QShortcut::activated, this, [this](){
        if (windowState().testFlag(Qt::WindowFullScreen))
            toggleFullScreen();
    });

    // Enable drag&dropping
    setAcceptDrops(true);

    // Make info dialog object
    info = new QVInfoDialog(this);

    // Timer for slideshow
    slideshowTimer = new QTimer(this);
    connect(slideshowTimer, &QTimer::timeout, this, &MainWindow::slideshowAction);

    // Timer for updating titlebar after zoom change
    zoomTitlebarUpdateTimer = new QTimer(this);
    zoomTitlebarUpdateTimer->setSingleShot(true);
    zoomTitlebarUpdateTimer->setInterval(50);
    connect(zoomTitlebarUpdateTimer, &QTimer::timeout, this, &MainWindow::buildWindowTitle);

    // Context menu
    auto &actionManager = qvApp->getActionManager();

    contextMenu = new QVMenu(this);
    contextMenu->setProperty("isContextMenu", true);

    actionManager.addCloneOfAction(contextMenu, "open");
    actionManager.addCloneOfAction(contextMenu, "openurl");
    contextMenu->addMenu(actionManager.buildRecentsMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildOpenWithMenu(contextMenu));
#ifdef Q_OS_MACOS
    actionManager.addCloneOfAction(contextMenu, "openwithplaceholder");
#endif
    actionManager.addCommandsMenu(contextMenu, this);
    actionManager.addCloneOfAction(contextMenu, "opencontainingfolder");
    actionManager.addCloneOfAction(contextMenu, "showfileinfo");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "rename");
    actionManager.addCloneOfAction(contextMenu, "delete");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "nextfile");
    actionManager.addCloneOfAction(contextMenu, "previousfile");
    contextMenu->addSeparator();
    contextMenu->addMenu(actionManager.buildSortMenu(contextMenu));
    contextMenu->addSeparator();
    contextMenu->addMenu(actionManager.buildViewMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildToolsMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildHelpMenu(contextMenu));

    connect(contextMenu, &QMenu::triggered, this, [this](QAction *triggeredAction){
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Initialize menubar
    setMenuBar(actionManager.buildMenuBar(this));
    // Stop actions conflicting with the window's actions
    const auto menubarActions = ActionManager::getAllNestedActions(menuBar()->actions());
    for (auto action : menubarActions)
    {
        action->setShortcutContext(Qt::WidgetShortcut);
    }
    connect(menuBar(), &QMenuBar::triggered, this, [this](QAction *triggeredAction){
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Add all actions to this window so keyboard shortcuts are always triggered
    // using virtual menu to hold them so i can connect to the triggered signal
    virtualMenu = new QMenu(this);
    const auto &actionKeys = actionManager.getActionLibrary().keys();
    for (const QString &key : actionKeys)
    {
        actionManager.addCloneOfAction(virtualMenu, key);
    }
    addActions(virtualMenu->actions());
    connect(virtualMenu, &QMenu::triggered, this, [this](QAction *triggeredAction){
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Enable actions related to having a window
    disableActions();

    // Connect functions to application components
    connect(&qvApp->getShortcutManager(), &ShortcutManager::shortcutsUpdated, this, &MainWindow::shortcutsUpdated);
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this, &MainWindow::settingsUpdated);
    settingsUpdated();

    // Timer for delayed-load Open With menu
    populateOpenWithTimer = new QTimer(this);
    populateOpenWithTimer->setSingleShot(true);
    populateOpenWithTimer->setInterval(250);
    connect(populateOpenWithTimer, &QTimer::timeout, this, &MainWindow::requestPopulateOpenWithMenu);

    // Connection for open with menu population futurewatcher
    connect(&openWithFutureWatcher, &QFutureWatcher<QList<OpenWith::OpenWithItem>>::finished, this, [this](){
        populateOpenWithMenu(openWithFutureWatcher.result());
    });

    QSettings settings;

    if (!sessionStateToLoad.isEmpty())
    {
        loadSessionState(sessionStateToLoad, true);
    }
    else
    {
        // Load window geometry
        restoreGeometry(settings.value("geometry").toByteArray());
    }

    // Show welcome dialog on first launch
    if (!settings.value("firstlaunch", false).toBool())
    {
        settings.setValue("firstlaunch", true);
        settings.setValue("configversion", VERSION);
        qvApp->openWelcomeDialog(this);
    }
}

MainWindow::~MainWindow()
{
    delete ui;
}

bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowActivate && !qvApp->getIsApplicationQuitting())
    {
        lastActivated.start();
    }
    return QMainWindow::event(event);
}

void MainWindow::contextMenuEvent(QContextMenuEvent *event)
{
#ifdef COCOA_LOADED
    // Workaround to show native context menus on macOS
    QVCocoaFunctions::showMenu(contextMenu, event->pos(), windowHandle());
#else
    contextMenu->popup(event->globalPos());
#endif

    QMainWindow::contextMenuEvent(event);
}

void MainWindow::showEvent(QShowEvent *event)
{
    connect(windowHandle(), &QWindow::screenChanged, graphicsView, &QVGraphicsView::refreshDisplayColorSpace, Qt::UniqueConnection);

#ifdef COCOA_LOADED
    // Defer full size content view until after geometry restoration (see comment in closeEvent)
    QTimer::singleShot(0, this, [this]() {
        QVCocoaFunctions::setFullSizeContentView(this, true);
    });
#endif

    if (!menuBar()->sizeHint().isEmpty())
    {
        ui->fullscreenLabel->setMargin(0);
        ui->fullscreenLabel->setMinimumHeight(menuBar()->sizeHint().height());
    }

    syncCalculatedZoomMode();
    syncStickyZoom();
    syncSortParameters();

    if (!sessionStateToLoad.isEmpty())
    {
        QTimer::singleShot(0, this, [this]() {
            loadSessionState(sessionStateToLoad, false);
            sessionStateToLoad = {};
        });
    }

    qvApp->addToActiveWindows(this);

    QMainWindow::showEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    isClosing = true;

#ifdef COCOA_LOADED
    // restoreGeometry tries to restore the client-area geometry captured by saveGeometry, but its
    // validation logic clamps the restored height under the assumption that additional vertical
    // space must be reserved for the titlebar. That assumption is not valid with full size content
    // view, where the titlebar overlaps the client area. To properly round-trip the geometry of a
    // full-height window, disable full size content view before saving the geometry, and when
    // creating a window, restore its geometry before enabling full size content view.
    QVCocoaFunctions::setFullSizeContentView(this, false);
#endif

    if (qvApp->getIsSessionStateSaveRequested())
        qvApp->addClosedWindowSessionState(getSessionState(), getLastActivatedTimestamp());

    QSettings settings;
    settings.setValue("geometry", saveGeometry());

    qvApp->deleteFromActiveWindows(this);
    qvApp->getActionManager().untrackClonedActions(contextMenu);
    qvApp->getActionManager().untrackClonedActions(menuBar());
    qvApp->getActionManager().untrackClonedActions(virtualMenu);

    QMainWindow::closeEvent(event);
}

void MainWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange)
    {
        const auto *changeEvent = static_cast<QWindowStateChangeEvent*>(event);
        if (windowState().testFlag(Qt::WindowFullScreen) != changeEvent->oldState().testFlag(Qt::WindowFullScreen))
            fullscreenChanged();
    }

    QMainWindow::changeEvent(event);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    updateTitlebarBubbleText();
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);

    const ViewportPosition viewportPos = getViewportPosition();
    const int adjustedViewportY = viewportPos.widgetY + viewportPos.obscuredHeight;
    const QRect headerRect = QRect(0, 0, width(), adjustedViewportY);
    const QRect viewportRect = rect().adjusted(0, adjustedViewportY, 0, 0);

    if (headerRect.isValid())
    {
        painter.eraseRect(headerRect);
    }

    if (viewportRect.isValid())
    {
        if (checkerboardBackground && getIsPixmapLoaded())
        {
            const int gridSize = 16;
            const QColor darkColor = QColor(204, 204, 204);
            const QColor lightColor = QColorConstants::White;
            const int numHorizontalSquares = (viewportRect.width() + (gridSize - 1)) / gridSize;
            const int numVerticalSquares = (viewportRect.height() + (gridSize - 1)) / gridSize;
            for (int iY = 0; iY < numVerticalSquares; iY++)
            {
                for (int iX = 0; iX < numHorizontalSquares; iX++)
                {
                    const bool isDarkSquare = (iX % 2) != (iY % 2);
                    painter.fillRect(
                        viewportRect.x() + (iX * gridSize),
                        viewportRect.y() + (iY * gridSize),
                        gridSize,
                        gridSize,
                        isDarkSquare ? darkColor : lightColor
                    );
                }
            }
        }
        else
        {
            const QColor &backgroundColor = customBackgroundColor.isValid() ? customBackgroundColor : painter.background().color();
            painter.fillRect(viewportRect, backgroundColor);

            if (getCurrentFileDetails().errorData.has_value())
            {
                const QVImageCore::ErrorData &errorData = getCurrentFileDetails().errorData.value();
                const QString errorMessage = tr("Error occurred opening\n%3\n%2 (Error %1)").arg(QString::number(errorData.errorNum), errorData.errorString, getCurrentFileDetails().fileInfo.fileName());
                painter.setFont(font());
                painter.setPen(Qv::getPerceivedBrightness(backgroundColor) > 0.5 ? QColorConstants::Black : QColorConstants::White);
                painter.drawText(viewportRect, errorMessage, QTextOption(Qt::AlignCenter));
            }
        }
    }
}

void MainWindow::fullscreenChanged()
{
    const bool isFullscreen = windowState().testFlag(Qt::WindowFullScreen);

    const auto fullscreenActions = qvApp->getActionManager().getAllClonesOfAction("fullscreen", this);
    for (const auto &fullscreenAction : fullscreenActions)
    {
        fullscreenAction->setText(isFullscreen ? tr("Exit F&ull Screen") : tr("Enter F&ull Screen"));
        fullscreenAction->setIcon(qvApp->iconFromFont(isFullscreen ? Qv::MaterialIcon::FullscreenExit : Qv::MaterialIcon::Fullscreen));
    }

    ui->fullscreenLabel->setVisible(isFullscreen && qvApp->getSettingsManager().getBoolean("fullscreendetails"));

    if (!isFullscreen && storedTitlebarHidden)
    {
        setTitlebarHidden(true);
        storedTitlebarHidden = false;
    }

    updateMenuBarVisible();

    graphicsView->setCursorVisible(true);
}

void MainWindow::pauseChanged()
{
    const bool isPaused = getIsMovieLoaded() && graphicsView->getLoadedMovie().state() != QVMovie::Running;

    const auto pauseActions = qvApp->getActionManager().getAllClonesOfAction("pause", this);
    for (const auto &pauseAction : pauseActions)
    {
        pauseAction->setText(isPaused ? tr("Res&ume") : tr("Pa&use"));
        pauseAction->setIcon(qvApp->iconFromFont(isPaused ? Qv::MaterialIcon::PlayArrow : Qv::MaterialIcon::Pause));
    }
}

void MainWindow::openFile(const QString &fileName, const QString &baseDir, const std::optional<int> initialFrameNumber)
{
    graphicsView->loadFile(fileName, baseDir, initialFrameNumber);
    cancelSlideshow();
}

void MainWindow::settingsUpdated()
{
    auto &settingsManager = qvApp->getSettingsManager();

    buildWindowTitle();

    //bgcolor
    customBackgroundColor = settingsManager.getBoolean("bgcolorenabled") ? QColor(settingsManager.getString("bgcolor")) : QColor();

    //checkerboardbackground
    checkerboardBackground = settingsManager.getBoolean("checkerboardbackground");

    // menubarenabled
    menuBarEnabled = settingsManager.getBoolean("menubarenabled");

#ifdef COCOA_LOADED
    // titlebaralwaysdark
    QVCocoaFunctions::setVibrancy(settingsManager.getBoolean("titlebaralwaysdark"), windowHandle());
#endif

    //slideshow timer
    slideshowTimer->setInterval(static_cast<int>(settingsManager.getDouble("slideshowtimer")*1000));

    ui->fullscreenLabel->setVisible(qvApp->getSettingsManager().getBoolean("fullscreendetails") && windowState().testFlag(Qt::WindowFullScreen));

    updateMenuBarVisible();

    shortcutsUpdated();

    // repaint in case background color changed
    update();
}

void MainWindow::shortcutsUpdated()
{
    // If esc is not used in a shortcut, let it exit fullscreen
    escShortcut->setKey(Qt::Key_Escape);

    const auto &actionLibrary = qvApp->getActionManager().getActionLibrary();
    for (const auto &action : actionLibrary)
    {
        if (action->shortcuts().contains(QKeySequence(Qt::Key_Escape)))
        {
            escShortcut->setKey({});
            return;
        }
    }
    if (canRunCustomCommand())
    {
        const auto commands = qvApp->getSettingsManager().getSetting(CustomCommand::settingKey).toList();
        for (const auto &value : commands)
        {
            const auto command = CustomCommand::fromVariant(value);
            if (ShortcutManager::stringListToKeySequenceList(command.shortcuts).contains(QKeySequence(Qt::Key_Escape)))
            {
                escShortcut->setKey({});
                return;
            }
        }
    }
}

void MainWindow::openRecent(int i)
{
    const QString &filePath = qvApp->getActionManager().getRecentsList().value(i).filePath;
    if (!QFile::exists(filePath))
    {
        qvApp->getActionManager().auditRecentsList(true);
    }
    graphicsView->loadFile(filePath);
    cancelSlideshow();
}

void MainWindow::fileChanged(const bool isRestoringState)
{
    populateOpenWithTimer->start();
    disableActions();

    if (info->isVisible())
        refreshProperties();
    buildWindowTitle();
    updateWindowFilePath();
    if (!isRestoringState)
        setWindowSize();
    pauseChanged();

    // full repaint to handle error message
    update();
}

void MainWindow::zoomLevelChanged()
{
    if (!zoomTitlebarUpdateTimer->isActive())
        zoomTitlebarUpdateTimer->start();
}

void MainWindow::syncCalculatedZoomMode()
{
    const bool isZoomToFit = graphicsView->getCalculatedZoomMode() == Qv::CalculatedZoomMode::ZoomToFit;
    const bool isFillWindow = graphicsView->getCalculatedZoomMode() == Qv::CalculatedZoomMode::FillWindow;
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("zoomtofit", this))
        action->setChecked(isZoomToFit);
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("fillwindow", this))
        action->setChecked(isFillWindow);
}

void MainWindow::syncStickyZoom()
{
    const bool value = graphicsView->getStickyZoom();
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("stickyzoom", this))
        action->setChecked(value);
}

void MainWindow::syncSortParameters()
{
    const Qv::SortMode mode = graphicsView->getSortMode();
    const bool descending = graphicsView->getSortDescending();
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("sortmode" + QString::number(static_cast<int>(mode)), this))
        action->setChecked(true);
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("sortdirection" + QString::number(static_cast<int>(descending)), this))
        action->setChecked(true);
    buildWindowTitle();
}

void MainWindow::disableActions()
{
    const auto &actionLibrary = qvApp->getActionManager().getActionLibrary();
    for (const auto &action : actionLibrary)
    {
        const auto &data = action->data().toStringList();
        const auto &clonesOfAction = qvApp->getActionManager().getAllClonesOfAction(data.first(), this);

        // Enable this window's actions when a file is loaded
        if (data.last().contains("disable"))
        {
            for (const auto &clone : clonesOfAction)
            {
                const auto &cloneData = clone->data().toStringList();
                if (cloneData.last() == "disable")
                {
                    clone->setEnabled(getIsPixmapLoaded());
                }
                else if (cloneData.last() == "framedisable")
                {
                    clone->setEnabled(getIsMovieLoaded() || getCurrentFileDetails().isMultiFrameImage);
                }
                else if (cloneData.last() == "gifdisable")
                {
                    clone->setEnabled(getIsMovieLoaded());
                }
                else if (cloneData.last() == "undodisable")
                {
                    clone->setEnabled(!lastDeletedFiles.isEmpty() && !lastDeletedFiles.top().pathInTrash.isEmpty());
                }
                else if (cloneData.last() == "folderdisable")
                {
                    clone->setEnabled(!getCurrentFileDetails().folderFileInfoList.isEmpty());
                }
                else if (cloneData.last() == "windowdisable")
                {
                    clone->setEnabled(true);
                }
            }
        }
    }

    emit customCommandAvailabilityChanged(canRunCustomCommand());
    shortcutsUpdated();

    const auto &openWithMenus = qvApp->getActionManager().getAllClonesOfMenu("openwith", this);
    for (const auto &menu : openWithMenus)
    {
        menu->setEnabled(getIsPixmapLoaded());
#ifdef Q_OS_MACOS
        menu->menuAction()->setVisible(getIsPixmapLoaded());
#endif
    }

#ifdef Q_OS_MACOS
    const auto &openWithPlaceholderActions = qvApp->getActionManager().getAllClonesOfAction("openwithplaceholder", this);
    for (const auto &action : openWithPlaceholderActions)
    {
        action->setVisible(!getIsPixmapLoaded());
    }
#endif
}

void MainWindow::requestPopulateOpenWithMenu()
{
    const QString filePath = getCurrentFileDetails().fileInfo.absoluteFilePath();
    openWithFutureWatcher.setFuture(QtConcurrent::run(
        [filePath]() -> QList<OpenWith::OpenWithItem> {
            if (filePath.isEmpty()) return {};
            return OpenWith::getOpenWithItems(filePath);
        }
    ));
}

void MainWindow::populateOpenWithMenu(const QList<OpenWith::OpenWithItem> &openWithItems)
{
    for (int i = 0; i < qvApp->getActionManager().getOpenWithMaxLength(); i++)
    {
        const auto clonedActions = qvApp->getActionManager().getAllClonesOfAction("openwith" + QString::number(i), this);
        for (const auto &action : clonedActions)
        {
            // If we are within the bounds of the open with list
            if (i < openWithItems.length())
            {
                auto openWithItem = openWithItems.value(i);

                action->setVisible(true);
                action->setIconVisibleInMenu(false); // Hide icon temporarily to speed up updates in certain cases
                action->setText(openWithItem.name);
                if (qvApp->getShowSubmenuIcons())
                {
                    if (!openWithItem.iconName.isEmpty())
                        action->setIcon(QIcon::fromTheme(openWithItem.iconName));
                    else
                        action->setIcon(openWithItem.icon);
                }
                auto data = action->data().toList();
                data.replace(1, QVariant::fromValue(openWithItem));
                action->setData(data);
                if (qvApp->getShowSubmenuIcons())
                    action->setIconVisibleInMenu(true);
            }
            else
            {
                action->setVisible(false);
            }
        }
    }
}

void MainWindow::refreshProperties()
{
    const QVImageCore::FileDetails &fileDetails = getCurrentFileDetails();
    info->setInfo(
        fileDetails.fileInfo,
        fileDetails.baseImageSize,
        fileDetails.isMovieLoaded ? graphicsView->getLoadedMovie().frameCount() : fileDetails.frameCount,
        fileDetails.isMovieLoaded ? graphicsView->getLoadedMovie().currentFrameNumber() : fileDetails.frameNumber
    );
}

void MainWindow::buildWindowTitle()
{
    QString newString = "qView";
    if (getCurrentFileDetails().fileInfo.isFile())
    {
        const QVImageCore::FileDetails &fileDetails = getCurrentFileDetails();
        const bool hasError = fileDetails.errorData.has_value();
        auto getFileName = [&]() { return fileDetails.fileInfo.fileName(); };
        auto getZoomLevel = [&]() { return QString::number((hasError ? 1.0 : graphicsView->getZoomLevel()) * 100.0, 'f', 1) + "%"; };
        auto getImageIndex = [&]() { return QString::number(fileDetails.loadedIndexInFolder + 1); };
        auto getImageCount = [&]() { return QString::number(fileDetails.folderFileInfoList.count()); };
        auto getImageWidth = [&]() { return QString::number(hasError ? 0 : fileDetails.baseImageSize.width()); };
        auto getImageHeight = [&]() { return QString::number(hasError ? 0 : fileDetails.baseImageSize.height()); };
        auto getFileSize = [&]() { return QVInfoDialog::formatBytes(hasError ? 0 : fileDetails.fileInfo.size()); };
        switch (qvApp->getSettingsManager().getEnum<Qv::TitleBarText>("titlebarmode")) {
        case Qv::TitleBarText::Minimal:
        {
            newString = getFileName();
            break;
        }
        case Qv::TitleBarText::Practical:
        {
            newString = getZoomLevel() + " - " + getImageIndex() + "/" + getImageCount() + " - " + getFileName();
            break;
        }
        case Qv::TitleBarText::Verbose:
        {
            newString = getZoomLevel() + " - " + getImageIndex() + "/" + getImageCount() + " - " + getFileName() + " - " +
                        getImageWidth() + "x" + getImageHeight() + " - " + getFileSize() + " - qView";
            break;
        }
        case Qv::TitleBarText::Custom:
        {
            newString = "";
            const QString customText = qvApp->getSettingsManager().getString("customtitlebartext");
            for (int i = 0; i < customText.length(); i++)
            {
                const QChar c = customText.at(i);
                if (c == '%')
                {
                    i++;
                    if (i >= customText.length()) break;
                    const QChar n = customText.at(i);
                    if (n == 'n') newString += getFileName();
                    else if (n == 'z') newString += getZoomLevel();
                    else if (n == 'i') newString += getImageIndex();
                    else if (n == 'c') newString += getImageCount();
                    else if (n == 'w') newString += getImageWidth();
                    else if (n == 'h') newString += getImageHeight();
                    else if (n == 's') newString += getFileSize();
                    else newString += n;
                }
                else newString += c;
            }
            break;
        }
        default:
            break;
        }
    }

    const bool titleChanged = newString != windowTitle();
    setWindowTitle(newString);

    // Update fullscreen label to titlebar text as well
    ui->fullscreenLabel->setText(newString);

    if (titleChanged)
        revealTitlebarBubble();
}

void MainWindow::updateWindowFilePath()
{
    if (!windowHandle())
        return;

    const bool shouldPopulate = getIsPixmapLoaded() && !getTitlebarHidden();
    windowHandle()->setFilePath(shouldPopulate ? getCurrentFileDetails().fileInfo.absoluteFilePath() : "");
}

void MainWindow::updateMenuBarVisible()
{
    bool alwaysVisible = false;
    bool hideWhenImmersive = false;
#ifdef Q_OS_MACOS
    alwaysVisible = true;
#else
    hideWhenImmersive = true;
#endif
    const auto isImmersive = [&]() { return getTitlebarHidden() || windowState().testFlag(Qt::WindowFullScreen); };
    menuBar()->setVisible(alwaysVisible || (menuBarEnabled && !(hideWhenImmersive && isImmersive())));
}

void MainWindow::updateTitlebarBubbleText()
{
    const int horizontalMargin = titlebarBubble->pos().x() * 2;
    const int horizontalPadding = titlebarBubble->contentsMargins().left() + titlebarBubble->contentsMargins().right();
    const int availableTextWidth = qMax(graphicsView->width() - horizontalMargin - horizontalPadding, 0);
    titlebarBubble->setText(titlebarBubble->fontMetrics().elidedText(windowTitle(), Qt::ElideRight, availableTextWidth));
    titlebarBubble->adjustSize();
}

void MainWindow::revealTitlebarBubble()
{
    titlebarBubbleHideTimer->stop();
    titlebarBubbleHideAnimation->stop();

    const bool shouldShow = !windowTitle().isEmpty() && !slideshowTimer->isActive() && getTitlebarHidden();
    if (!shouldShow)
    {
        titlebarBubble->hide();
        return;
    }

    updateTitlebarBubbleText();
    titlebarBubbleOpacityEffect->setOpacity(titlebarBubbleHideAnimation->startValue().toDouble());
    titlebarBubble->show();
    titlebarBubbleHideTimer->start();
}

bool MainWindow::getWindowOnTop() const
{
    const QWindow *winHandle = windowHandle();
    return winHandle && winHandle->flags().testFlag(Qt::WindowStaysOnTopHint);
}

bool MainWindow::getTitlebarHidden() const
{
    if (!windowHandle())
        return false;

#ifdef COCOA_LOADED
    return QVCocoaFunctions::getTitlebarHidden(this);
#else
    return !windowFlags().testFlag(Qt::WindowTitleHint);
#endif
}

void MainWindow::setTitlebarHidden(const bool shouldHide)
{
    if (!windowHandle())
        return;

    const auto customizeWindowFlags = [this](const Qt::WindowFlags flagsToChange, const bool on) {
        Qv::alterWindowFlags(this, [&](Qt::WindowFlags f) { return (on ? (f | flagsToChange) : (f & ~flagsToChange)) | Qt::CustomizeWindowHint; });
    };

#ifdef COCOA_LOADED
    QVCocoaFunctions::setTitlebarHidden(this, shouldHide);
    customizeWindowFlags(Qt::WindowCloseButtonHint | Qt::WindowMinMaxButtonsHint | Qt::WindowFullscreenButtonHint, !shouldHide);
#elif defined WIN32_LOADED
    customizeWindowFlags(Qt::WindowTitleHint | Qt::WindowMinMaxButtonsHint, !shouldHide);
#else
    customizeWindowFlags(Qt::WindowTitleHint, !shouldHide);
#endif

    const auto toggleTitlebarActions = qvApp->getActionManager().getAllClonesOfAction("toggletitlebar", this);
    for (const auto &toggleTitlebarAction : toggleTitlebarActions)
    {
        toggleTitlebarAction->setText(shouldHide ? tr("Show Title&bar") : tr("Hide Title&bar"));
    }

    updateWindowFilePath();
    updateMenuBarVisible();
    revealTitlebarBubble();
    update();
    graphicsView->fitOrConstrainImage();
}

void MainWindow::setWindowSize(const bool isReapplying, const bool isExplicitRequest)
{
    if (!getIsPixmapLoaded())
        return;

    //check if the program is configured to resize the window
    const auto windowResizeMode = qvApp->getSettingsManager().getEnum<Qv::WindowResizeMode>("windowresizemode");
    const bool shouldResize =
        isExplicitRequest ||
        windowResizeMode == Qv::WindowResizeMode::WhenOpeningImages ||
        (windowResizeMode == Qv::WindowResizeMode::WhenLaunching && justLaunchedWithImage);
    if (!shouldResize)
        return;

    justLaunchedWithImage = false;

    //check if window is maximized or fullscreened
    if (windowState().testFlag(Qt::WindowMaximized) || windowState().testFlag(Qt::WindowFullScreen))
        return;

    const qreal minWindowResizedPercentage = qvApp->getSettingsManager().getInteger("minwindowresizedpercentage")/100.0;
    const qreal maxWindowResizedPercentage = qvApp->getSettingsManager().getInteger("maxwindowresizedpercentage")/100.0;

    // Try to grab the current screen
    QScreen *currentScreen = screenContaining(frameGeometry());
    // If completely offscreen, use first screen as fallback
    if (!currentScreen)
        currentScreen = QGuiApplication::screens().at(0);

    QSize extraWidgetsSize { 0, 0 };

    if (menuBar()->isVisible())
        extraWidgetsSize.rheight() += menuBar()->height();

    const int titlebarOverlap = getTitlebarOverlap();
    if (titlebarOverlap != 0)
        extraWidgetsSize.rheight() += titlebarOverlap;

    const QSize windowFrameSize = frameGeometry().size() - geometry().size();
    const QSize hardLimitSize = currentScreen->availableSize() - windowFrameSize - extraWidgetsSize;
    const QSize screenSize = currentScreen->size();
    const QSize minWindowSize = (screenSize * minWindowResizedPercentage).boundedTo(hardLimitSize);
    const QSize maxWindowSize = (screenSize * qMax(maxWindowResizedPercentage, minWindowResizedPercentage)).boundedTo(hardLimitSize);
    const bool isZoomFixed = (graphicsView->getStickyZoom() || isReapplying) && !graphicsView->getCalculatedZoomMode().has_value();
    const QSizeF imageSize = graphicsView->getEffectiveOriginalSize() * (isZoomFixed ? graphicsView->getZoomLevel() : 1.0);
    const int fitOverscan = graphicsView->getFitOverscan();
    const QSize fitOverscanSize = QSize(fitOverscan * 2, fitOverscan * 2);
    const LogicalPixelFitter fitter = graphicsView->getPixelFitter();
    const bool enforceMinSizeBothDimensions = false;

    QSize targetSize = fitter.snapSize(imageSize) - fitOverscanSize;

    const bool limitToMin = targetSize.width() < minWindowSize.width() && targetSize.height() < minWindowSize.height();
    const bool limitToMax = targetSize.width() > maxWindowSize.width() || targetSize.height() > maxWindowSize.height();
    if (limitToMin || limitToMax)
    {
        const QSizeF enforcedSize = fitter.unsnapSize(limitToMin ? minWindowSize : maxWindowSize) + fitOverscanSize;
        const qreal fitRatio = qMin(enforcedSize.width() / imageSize.width(), enforcedSize.height() / imageSize.height());
        targetSize = fitter.snapSize(imageSize * fitRatio) - fitOverscanSize;
    }

    if (enforceMinSizeBothDimensions)
        targetSize = targetSize.expandedTo(minWindowSize);

    const bool recenterImage = isZoomFixed && geometry().size() != targetSize + extraWidgetsSize;

    const auto afterMatchingSizeMode = qvApp->getSettingsManager().getEnum<Qv::AfterMatchingSize>("aftermatchingsizemode");
    const QPoint referenceCenter =
        afterMatchingSizeMode == Qv::AfterMatchingSize::CenterOnPrevious ? geometry().center() :
        afterMatchingSizeMode == Qv::AfterMatchingSize::CenterOnScreen ? currentScreen->availableGeometry().center() :
        QPoint();

    // Resize window first, reposition later
    // This is smoother than a single geometry set for some reason
    resize(targetSize + extraWidgetsSize);
    QRect newRect = geometry();

    if (afterMatchingSizeMode != Qv::AfterMatchingSize::AvoidRepositioning)
        newRect.moveCenter(referenceCenter);

    // Ensure titlebar is not above or below the available screen area
    const QRect availableScreenRect = currentScreen->availableGeometry();
    const int topFrameHeight = geometry().top() - frameGeometry().top();
    const int windowMinY = availableScreenRect.top() + topFrameHeight;
    const int windowMaxY = availableScreenRect.top() + availableScreenRect.height() - titlebarOverlap;
    if (newRect.top() < windowMinY)
        newRect.moveTop(windowMinY);
    if (newRect.top() > windowMaxY)
        newRect.moveTop(windowMaxY);

    // Reposition window
    setGeometry(newRect);

    if (recenterImage)
        graphicsView->centerImage();
}

// Initially copied from Qt source code (QGuiApplication::screenAt) and then customized
QScreen *MainWindow::screenContaining(const QRect &rect)
{
    QScreen *bestScreen = nullptr;
    int bestScreenArea = 0;
    QVarLengthArray<const QScreen *, 8> visitedScreens;
    const auto screens = QGuiApplication::screens();
    for (const QScreen *screen : screens) {
        if (visitedScreens.contains(screen))
            continue;
        // The virtual siblings include the screen itself, so iterate directly
        const auto siblings = screen->virtualSiblings();
        for (QScreen *sibling : siblings) {
            const QRect intersect = sibling->geometry().intersected(rect);
            const int area = intersect.width() * intersect.height();
            if (area > bestScreenArea) {
                bestScreen = sibling;
                bestScreenArea = area;
            }
            visitedScreens.append(sibling);
        }
    }
    return bestScreen;
}

const QJsonObject MainWindow::getSessionState() const
{
    QJsonObject state;

    state["geometry"] = QString(saveGeometry().toBase64());

    state["windowOnTop"] = getWindowOnTop();

    state["titlebarHidden"] = getTitlebarHidden();

    if (getIsPixmapLoaded())
    {
        state["path"] = getCurrentFileDetails().fileInfo.absoluteFilePath();

        if (getCurrentFileDetails().folderFileInfoList.getIsRecursive())
            state["baseDir"] = getCurrentFileDetails().folderFileInfoList.getBaseDir();

        if (getCurrentFileDetails().isMultiFrameImage)
            state["frameNumber"] = getCurrentFileDetails().frameNumber;
    }

    state["graphicsView"] = graphicsView->getSessionState();

    return state;
}

void MainWindow::loadSessionState(const QJsonObject &state, const bool isInitialPhase)
{
    if (isInitialPhase)
    {
        restoreGeometry(QByteArray::fromBase64(state["geometry"].toString().toUtf8()));

        graphicsView->loadSessionState(state["graphicsView"].toObject());

        return;
    }

    if (state["windowOnTop"].toBool() != getWindowOnTop())
        toggleWindowOnTop();

    if (state["titlebarHidden"].toBool() != getTitlebarHidden())
        toggleTitlebarHidden();

    const QString path = state["path"].toString();
    const QString baseDir = state.contains("baseDir") ? state["baseDir"].toString() : "";
    if (!path.isEmpty())
    {
        const auto initialFrameNumber = state.contains("frameNumber") ? std::optional(state["frameNumber"].toInt()) : std::nullopt;
        graphicsView->setLoadIsFromSessionRestore(true);
        openFile(path, baseDir, initialFrameNumber);
    }
}

void MainWindow::setJustLaunchedWithImage(bool value)
{
    justLaunchedWithImage = value;
}

void MainWindow::openUrl(const QUrl &url)
{
    if (!url.isValid())
    {
        QMessageBox::critical(this, tr("Error"), tr("Error: URL is invalid"));
        return;
    }

    const auto showFileError = [this](const QString &error) {
        QMessageBox::critical(this, tr("Error"), tr("Error saving temporary file: %1").arg(error));
    };

    auto *tempFile = new UrlDownload;
    tempFile->setFileTemplate(temporaryImageFileTemplate());
    if (!tempFile->open())
    {
        const auto error = tempFile->errorString();
        delete tempFile;
        showFileError(error);
        return;
    }

    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto *reply = networkAccessManager.get(request);
    reply->setReadBufferSize(256 * 1024);
    tempFile->setParent(reply);

    auto *progressDialog = new QProgressDialog(tr("Downloading image..."), tr("Cancel"), 0, 0, this);
    progressDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    progressDialog->setAutoClose(false);
    progressDialog->setAutoReset(false);
    progressDialog->setWindowTitle(tr("Open URL..."));

    const auto writeAvailableData = [reply, tempFile] {
        const auto bytes = reply->readAll();
        if (tempFile->write(bytes) == bytes.size())
            return true;
        tempFile->writeError = tempFile->errorString();
        return false;
    };

    connect(progressDialog, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::readyRead, reply, [reply, writeAvailableData] {
        if (!writeAvailableData())
            reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, progressDialog, [progressDialog](qint64 bytesReceived, qint64 bytesTotal) {
        if (bytesTotal > 0)
        {
            progressDialog->setMaximum(100);
            progressDialog->setValue(qRound(100.0 * bytesReceived / bytesTotal));
        }
        else
            progressDialog->setMaximum(0);
    });
    connect(reply, &QNetworkReply::finished, progressDialog, [this, reply, tempFile, progressDialog, writeAvailableData, showFileError] {
        progressDialog->hide();
        progressDialog->deleteLater();
        reply->deleteLater();
        if (isClosing)
            return;

        QByteArray format;
        QString imageError;
        if (reply->error() == QNetworkReply::NoError && writeAvailableData())
        {
            if (tempFile->flush() && tempFile->seek(0))
            {
                QImageReader reader(tempFile);
                if (reader.canRead())
                    format = reader.format();
                if (format.isEmpty())
                    imageError = reader.errorString();
            }
            else
                tempFile->writeError = tempFile->errorString();
        }
        tempFile->close();

        if (!tempFile->writeError.isEmpty())
            showFileError(tempFile->writeError);
        else if (reply->error() == QNetworkReply::OperationCanceledError)
            return;
        else if (reply->error() != QNetworkReply::NoError)
            QMessageBox::critical(this, tr("Error"), reply->errorString());
        else if (format.isEmpty())
            QMessageBox::critical(this, tr("Error"), imageError);
        else
        {
            if (!tempFile->rename(tempFile->fileName() + QLatin1Char('.') + QString::fromLatin1(format)))
            {
                showFileError(tempFile->errorString());
                return;
            }

            // Keep the file available to other qView windows until the application exits.
            tempFile->setParent(qvApp);

            openFile(tempFile->fileName());
        }
    });
    progressDialog->open();
}

void MainWindow::pickUrl()
{
    auto inputDialog = new QInputDialog(this);
    inputDialog->setWindowTitle(tr("Open URL..."));
    inputDialog->setLabelText(tr("URL of a supported image file:"));
    inputDialog->resize(350, inputDialog->height());
    inputDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    connect(inputDialog, &QInputDialog::finished, this, [inputDialog, this](int result) {
        if (result)
        {
            const auto url = QUrl(inputDialog->textValue());
            openUrl(url);
        }
        inputDialog->deleteLater();
    });
    inputDialog->open();
}

void MainWindow::reloadFile()
{
    graphicsView->reloadFile();
}

bool MainWindow::canRunCustomCommand() const
{
    return getIsPixmapLoaded() && !getCurrentFileDetails().fileInfo.filePath().isEmpty();
}

void MainWindow::showStatusMessage(const QString &message)
{
    statusMessageOverlay->appendMessage(message);
}

void MainWindow::runCustomCommand(const CustomCommand &command)
{
    if (!canRunCustomCommand() || command.program.isEmpty())
        return;

    const auto file = getCurrentFileDetails().fileInfo;
    if (command.confirm && QMessageBox::question(
        this,
        tr("Run Command"),
        tr("Run \"%1\" on \"%2\"?").arg(command.name, file.fileName()),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No
    ) != QMessageBox::Yes)
        return;

    if (command.program == CustomCommand::scriptTextProgram)
    {
        QVScriptRunner::runText(*this, command.arguments);
        return;
    }

    if (command.program == CustomCommand::scriptFileProgram)
    {
        QVScriptRunner::runFile(*this, file.absoluteDir().absoluteFilePath(command.arguments));
        return;
    }

    // Substitute after splitting so the path is never interpreted as argument syntax.
    auto arguments = QProcess::splitCommand(command.arguments);
    const auto filePath = QDir::toNativeSeparators(file.absoluteFilePath());
    for (auto &argument : arguments)
        argument.replace(CustomCommand::filePathPlaceholder, filePath);

    auto *launch = new QFutureWatcher<QString>(qvApp);
    connect(launch, &QFutureWatcher<QString>::finished, qvApp, [launch, window = QPointer<MainWindow>(this), name = command.name] {
        const auto detail = launch->result();
        launch->deleteLater();
        if (detail.isEmpty() || qvApp->getIsApplicationQuitting())
            return;

        auto *message = new QMessageBox(
            QMessageBox::Critical,
            tr("Could Not Run Command"),
            tr("Could not start \"%1\".\n%2").arg(name, detail),
            QMessageBox::Ok,
            window
        );
        message->setTextFormat(Qt::PlainText);
        message->setAttribute(Qt::WA_DeleteOnClose);
        message->open();
    });

    launch->setFuture(QtConcurrent::run([program = command.program, arguments, directory = file.absolutePath()] {
        QProcess process;
        process.setProgram(program);
        process.setArguments(arguments);
        process.setWorkingDirectory(directory);
        process.setStandardInputFile(QProcess::nullDevice());
        process.setStandardOutputFile(QProcess::nullDevice());
        process.setStandardErrorFile(QProcess::nullDevice());
        return process.startDetached() ? QString() : process.errorString();
    }));
}

void MainWindow::openWith(const OpenWith::OpenWithItem &openWithItem)
{
    OpenWith::openWith(getCurrentFileDetails().fileInfo.absoluteFilePath(), openWithItem);
}

void MainWindow::openContainingFolder()
{
    if (!getIsPixmapLoaded())
        return;

    const QFileInfo selectedFileInfo = getCurrentFileDetails().fileInfo;

#ifdef WIN32_LOADED
    QString pathToSelect = QDir::toNativeSeparators(selectedFileInfo.absoluteFilePath());
    if (pathToSelect.length() > 259 && pathToSelect.startsWith(R"(\\)"))
    {
        // The Shell API seems to handle long paths, unless they are UNC :(
        pathToSelect = QVWin32Functions::getShortPath(pathToSelect);
        if (pathToSelect.isEmpty())
            return;
    }
    QVWin32Functions::showInExplorer(pathToSelect);
#elif defined Q_OS_MACOS
    QProcess::execute("open", QStringList() << "-R" << selectedFileInfo.absoluteFilePath());
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(selectedFileInfo.absolutePath()));
#endif
}

void MainWindow::showFileInfo()
{
    refreshProperties();
    info->show();
    info->raise();
    info->activateWindow();
}

void MainWindow::askDeleteFile(bool permanent)
{
    if (!permanent && !qvApp->getSettingsManager().getBoolean("askdelete"))
    {
        deleteFile(permanent);
        return;
    }

    const QFileInfo &fileInfo = getCurrentFileDetails().fileInfo;
    const QString fileName = getCurrentFileDetails().fileInfo.fileName();

    if (!fileInfo.isWritable())
    {
        QMessageBox::critical(this, tr("Error"), tr("Can't delete %1:\nNo write permission or file is read-only.").arg(fileName));
        return;
    }

    QString messageText;
    if (permanent)
    {
        messageText = tr("Are you sure you want to permanently delete %1? This can't be undone.").arg(fileName);
    }
    else
    {
#ifdef Q_OS_WIN
        messageText = tr("Are you sure you want to move %1 to the Recycle Bin?").arg(fileName);
#else
        messageText = tr("Are you sure you want to move %1 to the Trash?").arg(fileName);
#endif
    }

    auto *msgBox = new QMessageBox(QMessageBox::Question, tr("Delete"), messageText,
                       QMessageBox::Yes | QMessageBox::No, this);
    if (!permanent)
        msgBox->setCheckBox(new QCheckBox(tr("Do not ask again")));

    connect(msgBox, &QMessageBox::finished, this, [this, msgBox, permanent](int result){
        if (result != QMessageBox::Yes)
            return;

        if (!permanent)
        {
            QSettings settings;
            settings.beginGroup("options");
            settings.setValue("askdelete", !msgBox->checkBox()->isChecked());
            qvApp->getSettingsManager().loadSettings();
        }
        this->deleteFile(permanent);
    });

    msgBox->open();
}

void MainWindow::deleteFile(bool permanent)
{
    const QFileInfo &fileInfo = getCurrentFileDetails().fileInfo;
    const QString filePath = fileInfo.absoluteFilePath();
    const QString fileName = fileInfo.fileName();

    graphicsView->closeImage(true);

    bool success;
    QString trashFilePath;
    if (permanent)
    {
        success = QFile::remove(filePath);
    }
    else
    {
        QFile file(filePath);
        success = file.moveToTrash();
        if (success)
            trashFilePath = file.fileName();
    }

    if (!success || QFile::exists(filePath))
    {
        openFile(filePath);
        QMessageBox::critical(this, tr("Error"), tr("Can't delete %1.").arg(fileName));
        return;
    }

    qvApp->getActionManager().auditRecentsList(true);
    qvApp->invalidateFolderListings();

    auto afterDelete = qvApp->getSettingsManager().getEnum<Qv::AfterDelete>("afterdelete");
    if (afterDelete == Qv::AfterDelete::MoveForward)
        nextFile();
    else if (afterDelete == Qv::AfterDelete::MoveBack)
        previousFile();

    if (!trashFilePath.isEmpty())
        lastDeletedFiles.push({trashFilePath, filePath});

    disableActions();
}

void MainWindow::undoDelete()
{
    if (lastDeletedFiles.isEmpty())
        return;

    const DeletedPaths lastDeletedFile = lastDeletedFiles.pop();
    // Update the Restore from Trash action now that its history has changed
    disableActions();

    if (lastDeletedFile.pathInTrash.isEmpty() || lastDeletedFile.previousPath.isEmpty())
        return;

    const QFileInfo fileInfo(lastDeletedFile.pathInTrash);
    if (!fileInfo.isWritable())
    {
        QMessageBox::critical(this, tr("Error"), tr("Can't undo deletion of %1:\n"
                                                    "No write permission or file is read-only.").arg(fileInfo.fileName()));
        return;
    }

    bool success = QFile::rename(lastDeletedFile.pathInTrash, lastDeletedFile.previousPath);
    if (!success)
    {
        QMessageBox::critical(this, tr("Error"), tr("Failed undoing deletion of %1.").arg(fileInfo.fileName()));
        return;
    }

    qvApp->invalidateFolderListings();
    openFile(lastDeletedFile.previousPath);
}

void MainWindow::copy()
{
    auto *mimeData = graphicsView->getMimeData();
    if (!mimeData->hasImage() || !mimeData->hasUrls())
    {
        mimeData->deleteLater();
        return;
    }

    QApplication::clipboard()->setMimeData(mimeData);
}

void MainWindow::paste(MainWindow *window)
{
    const auto *clipboard = QApplication::clipboard();
    const QMimeData *mimeData = clipboard->mimeData();
    if (mimeData == nullptr)
        return;

    const auto targetWindow = [window] {
        return window ? window : qvApp->getMainWindow(false);
    };

    if (mimeData->hasText())
    {
        auto url = QUrl(mimeData->text());

        if (url.isValid() && (url.scheme() == "http" || url.scheme() == "https"))
        {
            targetWindow()->openUrl(url);
            return;
        }
    }

    if (mimeData->hasUrls())
    {
        targetWindow()->graphicsView->loadMimeData(mimeData);
        return;
    }

    const QImage image = clipboard->image();
    if (image.isNull())
        return;

    auto tempFile = std::make_unique<QTemporaryFile>(temporaryImageFileTemplate());
    const auto showFileError = [window](const QString &error) {
        auto *dialogParent = window ? window : QApplication::activeWindow();
        QMessageBox::critical(dialogParent, tr("Error"), tr("Error saving temporary file: %1").arg(error));
    };
    if (!tempFile->open())
    {
        showFileError(tempFile->errorString());
        return;
    }

    QImageWriter writer(tempFile.get(), "png");
    if (!writer.write(image))
    {
        showFileError(writer.errorString());
        return;
    }
    if (!tempFile->flush())
    {
        showFileError(tempFile->errorString());
        return;
    }

    tempFile->close();
    // Renaming releases the native handle while keeping automatic removal enabled.
    const auto path = tempFile->fileName() + ".png";
    if (!tempFile->rename(path))
    {
        showFileError(tempFile->errorString());
        return;
    }

    tempFile->setParent(qvApp);
    tempFile.release();
    targetWindow()->openFile(path);
}

void MainWindow::rename()
{
    if (!getIsPixmapLoaded())
        return;

    auto *renameDialog = new QVRenameDialog(this, getCurrentFileDetails().fileInfo);
    connect(renameDialog, &QVRenameDialog::newFileToOpen, this, [this](const QString &filePath) {
        qvApp->invalidateFolderListings();
        openFile(filePath);
    });
    connect(renameDialog, &QVRenameDialog::readyToRenameFile, this, [this]() {
        if (auto device = graphicsView->getLoadedMovie().device()) {
            device->close();
        }
    });

    renameDialog->open();
}

void MainWindow::zoomIn()
{
    graphicsView->zoomIn();
}

void MainWindow::zoomOut()
{
    graphicsView->zoomOut();
}

void MainWindow::zoomCustom()
{
    bool ok;
    const double oldValue = graphicsView->getZoomLevel() * 100.0;
    const double newValue = QInputDialog::getDouble(this, tr("Set Zoom Level"), tr("Zoom Level (%):"), oldValue, 1.0, 10000.0, 1, &ok);
    if (!ok) return;
    graphicsView->zoomAbsolute(newValue / 100.0, Qv::CalculateViewportCenterPos);
    graphicsView->fitOrConstrainImage();
}

void MainWindow::originalSize()
{
    graphicsView->setCalculatedZoomMode(Qv::CalculatedZoomMode::OriginalSize);
}

void MainWindow::setZoomToFit(const bool value)
{
    graphicsView->setCalculatedZoomMode(value ? std::optional(Qv::CalculatedZoomMode::ZoomToFit) : std::nullopt);
}

void MainWindow::setFillWindow(const bool value)
{
    graphicsView->setCalculatedZoomMode(value ? std::optional(Qv::CalculatedZoomMode::FillWindow) : std::nullopt);
}

void MainWindow::setStickyZoom(const bool value)
{
    graphicsView->setStickyZoom(value);
}

void MainWindow::setSortMode(const Qv::SortMode mode)
{
    graphicsView->setSortMode(mode);
}

void MainWindow::setSortDescending(const bool descending)
{
    graphicsView->setSortDescending(descending);
}

void MainWindow::rotateRight()
{
    graphicsView->rotateImage(90);
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::rotateLeft()
{
    graphicsView->rotateImage(-90);
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::mirror()
{
    graphicsView->mirrorImage();
    graphicsView->fitOrConstrainImage();
}

void MainWindow::flip()
{
    graphicsView->flipImage();
    graphicsView->fitOrConstrainImage();
}

void MainWindow::resetTransformation()
{
    graphicsView->resetTransformation();
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::firstFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::First);
}

void MainWindow::jumpBack()
{
    graphicsView->goToFile(Qv::GoToFileMode::JumpBack);
}

void MainWindow::jumpForward()
{
    graphicsView->goToFile(Qv::GoToFileMode::JumpForward);
}

void MainWindow::previousFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Previous);
}

void MainWindow::nextFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Next);
}

void MainWindow::lastFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Last);
}

void MainWindow::randomFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Random);
}

void MainWindow::saveFrameAs()
{
    QSettings settings;
    settings.beginGroup("recents");
    if (!getIsMovieLoaded())
        return;

    if (graphicsView->getLoadedMovie().state() == QVMovie::Running)
    {
        pause();
    }
    QFileDialog *saveDialog = new QFileDialog(this, tr("Save Frame As..."));
    saveDialog->setDirectory(settings.value("lastFileDialogDir", QDir::homePath()).toString());
    saveDialog->setNameFilters(qvApp->getNameFilterList());
    saveDialog->selectFile(getCurrentFileDetails().fileInfo.baseName() + "-" + QString::number(graphicsView->getLoadedMovie().currentFrameNumber()) + ".png");
    saveDialog->setDefaultSuffix("png");
    saveDialog->setAcceptMode(QFileDialog::AcceptSave);
    saveDialog->open();
    connect(saveDialog, &QFileDialog::fileSelected, this, [this](const QString &fileName){
        if (!graphicsView->getLoadedMovie().currentImage().save(fileName, nullptr, 100))
            return;
        qvApp->invalidateFolderListings();
    });
}

void MainWindow::pause()
{
    if (!getIsMovieLoaded())
        return;

    const bool isPausing = graphicsView->getLoadedMovie().state() == QVMovie::Running;
    graphicsView->setPaused(isPausing);
    pauseChanged();
}

void MainWindow::nextFrame()
{
    graphicsView->jumpToNextFrame();
    pauseChanged();
}

void MainWindow::previousFrame()
{
    graphicsView->jumpToPreviousFrame();
    pauseChanged();
}

void MainWindow::toggleSlideshow()
{
    const bool isStarting = !slideshowTimer->isActive();
    if (isStarting)
        slideshowTimer->start();
    else
        slideshowTimer->stop();
    const auto slideshowActions = qvApp->getActionManager().getAllClonesOfAction("slideshow", this);
    for (const auto &slideshowAction : slideshowActions)
    {
        slideshowAction->setText(isStarting ? tr("Stop S&lideshow") : tr("Start S&lideshow"));
        slideshowAction->setIcon(qvApp->iconFromFont(isStarting ? Qv::MaterialIcon::CancelPresentation : Qv::MaterialIcon::Slideshow));
    }
    if (isStarting)
    {
        slideshowSetOnTopFlag = qvApp->getSettingsManager().getBoolean("slideshowkeepswindowontop") && !getWindowOnTop();
        if (slideshowSetOnTopFlag)
            toggleWindowOnTop();
    }
    else
    {
        if (slideshowSetOnTopFlag && getWindowOnTop())
            toggleWindowOnTop();
    }
}

void MainWindow::cancelSlideshow()
{
    if (slideshowTimer->isActive())
        toggleSlideshow();
}

void MainWindow::slideshowAction()
{
    switch (qvApp->getSettingsManager().getEnum<Qv::SlideshowDirection>("slideshowdirection"))
    {
    case Qv::SlideshowDirection::Forward:
        nextFile();
        break;
    case Qv::SlideshowDirection::Backward:
        previousFile();
        break;
    case Qv::SlideshowDirection::Random:
        randomFile();
        break;
    }
}

void MainWindow::decreaseSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed()-25);
}

void MainWindow::resetSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(100);
}

void MainWindow::increaseSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed()+25);
}

void MainWindow::toggleFullScreen()
{
    // Note: This is only triggered by the menu action, so the logic here should be kept to a minimum. Anything that
    // needs to run even if the window manager initiated the change should be triggered by QEvent::WindowStateChange.

    // Disable updates during window state change to resolve visual glitches on macOS if the titlebar is hidden
    setUpdatesEnabled(false);

    if (windowState().testFlag(Qt::WindowFullScreen))
    {
        setWindowState(storedWindowState);
    }
    else
    {
        storedWindowState = windowState();

        // Restore the titlebar if it was hidden because the window manager might do something special with the
        // titlebar (e.g. macOS) in fullscreen mode or get confused by the titlebar being hidden (e.g. Windows).
        storedTitlebarHidden = getTitlebarHidden();
        if (storedTitlebarHidden)
            setTitlebarHidden(false);

        showFullScreen();
    }

    setUpdatesEnabled(true);
}

void MainWindow::toggleWindowOnTop()
{
    if (!windowHandle())
        return;

    const bool targetValue = !getWindowOnTop();

    Qv::alterWindowFlags(this, [&](Qt::WindowFlags f) { return f.setFlag(Qt::WindowStaysOnTopHint, targetValue); });

    if (info->windowHandle())
        Qv::alterWindowFlags(info, [&](Qt::WindowFlags f) { return f.setFlag(Qt::WindowStaysOnTopHint, targetValue); });

    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("windowontop", this))
        action->setChecked(targetValue);

#ifdef COCOA_LOADED
    // Make sure window still participates in Mission Control
    QVCocoaFunctions::setWindowCollectionBehaviorManaged(this);
#endif

    emit qvApp->windowOnTopChanged();
}

void MainWindow::toggleTitlebarHidden()
{
    if (windowState().testFlag(Qt::WindowFullScreen))
        return;

    setTitlebarHidden(!getTitlebarHidden());
}

int MainWindow::getTitlebarOverlap() const
{
#ifdef COCOA_LOADED
    // To account for fullsizecontentview on mac
    return QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
#endif

    return 0;
}

MainWindow::ViewportPosition MainWindow::getViewportPosition() const
{
    ViewportPosition result;
    // This accounts for anything that may be above the viewport such as the menu bar (if it's inside
    // the window) and/or the label that displays titlebar text in full screen mode.
    result.widgetY = windowHandle() ? graphicsView->mapTo(this, QPoint()).y() : 0;
    // On macOS, part of the viewport may be additionally covered with the window's translucent
    // titlebar due to full size content view.
    result.obscuredHeight = qMax(getTitlebarOverlap() - result.widgetY, 0);
    return result;
}
