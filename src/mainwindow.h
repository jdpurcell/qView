#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "qvinfodialog.h"
#include "qvimagecore.h"
#include "qvgraphicsview.h"
#include "openwith.h"

#include <QMainWindow>
#include <QFutureWatcher>
#include <QShortcut>
#include <QNetworkAccessManager>
#include <QStack>

namespace Ui {
class MainWindow;
}

struct CustomCommand;

class QLabel;
class StatusMessageOverlay;
class QGraphicsOpacityEffect;
class QPropertyAnimation;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    struct DeletedPaths
    {
        QString pathInTrash;
        QString previousPath;
    };

    struct ViewportPosition
    {
        int widgetY;
        int obscuredHeight;
    };

    explicit MainWindow(QWidget *parent = nullptr, const QJsonObject &windowSessionState = {});
    ~MainWindow() override;

    void requestPopulateOpenWithMenu();

    void populateOpenWithMenu(const QList<OpenWith::OpenWithItem> &openWithItems);

    void refreshProperties();

    void buildWindowTitle();

    void updateWindowFilePath();

    void updateMenuBarVisible();

    bool getWindowOnTop() const;

    bool getTitlebarHidden() const;

    void setTitlebarHidden(const bool shouldHide);

    void setWindowSize(const bool isReapplying = false, const bool isExplicitRequest = false);

    void setJustLaunchedWithImage(bool value);

    QScreen *screenContaining(const QRect &rect);

    const QJsonObject getSessionState() const;

    void loadSessionState(const QJsonObject &state, const bool isInitialPhase);

    void openRecent(int i);

    void openUrl(const QUrl &url);

    void pickUrl();

    void reloadFile();

    void openContainingFolder();

    bool canRunCustomCommand() const;
    void showStatusMessage(const QString &message);
    void runCustomCommand(const CustomCommand &command);

    void openWith(const OpenWith::OpenWithItem &exec);

    void showFileInfo();

    void askDeleteFile(bool permanent = false);

    void deleteFile(bool permanent);

    void undoDelete();

    void copy();

    static void paste(MainWindow *window);

    void rename();

    void zoomIn();

    void zoomOut();

    void zoomCustom();

    void originalSize();

    void setZoomToFit(const bool value);

    void setFillWindow(const bool value);

    bool getStickyZoom() const { return graphicsView->getStickyZoom(); }
    Qv::SortMode getSortMode() const { return graphicsView->getSortMode(); }
    bool getSortDescending() const { return graphicsView->getSortDescending(); }

    void setStickyZoom(const bool value);

    void setSortMode(const Qv::SortMode mode);

    void setSortDescending(const bool descending);

    void rotateRight();

    void rotateLeft();

    void mirror();

    void flip();

    void resetTransformation();

    void firstFile();

    void jumpBack();

    void previousFile();

    void nextFile();

    void jumpForward();

    void lastFile();

    void randomFile();

    void saveFrameAs();

    void pause();

    void nextFrame();

    void previousFrame();

    void decreaseSpeed();

    void resetSpeed();

    void increaseSpeed();

    void toggleFullScreen();

    void toggleWindowOnTop();

    void toggleTitlebarHidden();

    int getTitlebarOverlap() const;

    ViewportPosition getViewportPosition() const;

    const QVImageCore::FileDetails& getCurrentFileDetails() const { return graphicsView->getCurrentFileDetails(); }

    bool hasFileOrPendingLoad() const { return graphicsView->hasFileOrPendingLoad(); }

    bool getIsPixmapLoaded() const { return getCurrentFileDetails().isPixmapLoaded; }

    bool getIsMovieLoaded() const { return getCurrentFileDetails().isMovieLoaded; }

    qint64 getLastActivatedTimestamp() const { return lastActivated.msecsSinceReference(); }

    bool getIsClosing() const { return isClosing; }

public slots:
    void openFile(const QString &fileName, const QString &baseDir = "", std::optional<int> initialFrameNumber = {});

    void toggleSlideshow();

    void slideshowAction();

    void cancelSlideshow();

    void fileChanged(bool isRestoringState);

    void zoomLevelChanged();

    void syncCalculatedZoomMode();

    void syncStickyZoom();

    void syncSortParameters();

    void disableActions();

signals:
    void customCommandAvailabilityChanged(bool available);

protected:
    bool event(QEvent *event) override;

    void contextMenuEvent(QContextMenuEvent *event) override;

    void showEvent(QShowEvent *event) override;

    void closeEvent(QCloseEvent *event) override;

    void changeEvent(QEvent *event) override;

    void resizeEvent(QResizeEvent *event) override;

    void paintEvent(QPaintEvent *event) override;

    void fullscreenChanged();

    void pauseChanged();

protected slots:
    void settingsUpdated();
    void shortcutsUpdated();

private:
    void updateTitlebarBubbleText();

    void revealTitlebarBubble();

    Ui::MainWindow *ui;
    QVGraphicsView *graphicsView;

    StatusMessageOverlay *statusMessageOverlay;
    QLabel *titlebarBubble;
    QGraphicsOpacityEffect *titlebarBubbleOpacityEffect;
    QTimer *titlebarBubbleHideTimer;
    QPropertyAnimation *titlebarBubbleHideAnimation;

    QMenu *contextMenu;
    QMenu *virtualMenu;

    QTimer *slideshowTimer;
    QTimer *zoomTitlebarUpdateTimer;

    QShortcut *escShortcut;

    QVInfoDialog *info;

    QColor customBackgroundColor;
    bool checkerboardBackground {false};
    bool menuBarEnabled {false};

    QJsonObject sessionStateToLoad;
    bool justLaunchedWithImage {false};
    bool isClosing {false};
    QElapsedTimer lastActivated;

    Qt::WindowStates storedWindowState {Qt::WindowNoState};
    bool storedTitlebarHidden {false};
    bool slideshowSetOnTopFlag {false};

    QNetworkAccessManager networkAccessManager;

    QStack<DeletedPaths> lastDeletedFiles;

    QTimer *populateOpenWithTimer;
    QFutureWatcher<QList<OpenWith::OpenWithItem>> openWithFutureWatcher;
};

#endif // MAINWINDOW_H
