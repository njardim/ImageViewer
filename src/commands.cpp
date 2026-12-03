// ViewerWindow, part 4 (decision D-30): the command table that drives the keyboard and
// the context menu, and the dialogs. See viewer.h for the other parts.
#include "viewer.h"

#include "about.h"
#include "appearance.h"
#include "openwith.h"

#include "formats.h"

#include <QActionGroup>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaEnum>
#include <QPushButton>
#include <QStandardPaths>
#include <QTranslator>
#include <QVBoxLayout>
#include <QtGui/private/qkeymapper_p.h> // the layout's alternatives for a key press, as QShortcut uses

#include <algorithm>
#include <utility>

void makeTransient(QWidget &widget, QWindow *parent)
{
    widget.winId();
    if (QWindow *handle = widget.windowHandle())
        handle->setTransientParent(parent);
}

const QList<ViewerWindow::CommandInfo> &ViewerWindow::commands()
{
    using C = Command;
    using K = QKeySequence;
    // The convention of D-48 (Ctrl is Command on macOS): single keys for viewing and navigating;
    // Shift + a key for that key's second command (its reverse or its alternative); Ctrl for the
    // platforms' application commands (files, clipboard, undo, settings, quit, zoom) and resets;
    // never Alt. A key that a MacBook reaches only with fn (Home, End, Page Up and Down, the
    // F keys, forward Delete) is never a command's only shortcut. The first shortcut is the one
    // menus show, so macOS lists its own first. By the owner's choice (D-78, D-79), Open is O, and
    // Shift+O, its second command, opens with another application; the information bar, shown at
    // startup, is I, and the information panel P (D-81). The toolbar is T, and the tone mapping, which
    // had it, Ctrl+T: a switch of the rendering, harder to press by chance (the owner, D-112).
#ifdef Q_OS_MACOS
    constexpr bool mac = true;
#else
    constexpr bool mac = false;
#endif
    const auto either = [](bool first, const K &a, const K &b) { return first ? QList<K>{a, b} : QList<K>{b, a}; };
    static const QList<CommandInfo> table = {
        {C::Open, {K(Qt::Key_O)}, false},
        {C::OpenRecent, {}, false}, // the context menu's submenu, as a menu of its own (the toolbar's button, D-125)
        {C::ClearRecent, {}, false},
        {C::ShowInFolder, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_E)}, false},
        {C::OpenWith, {}, false}, // the context menu's submenu, as a menu of its own (the toolbar's button)
        {C::OpenWithOther, {K(Qt::SHIFT | Qt::Key_O)}, false},
        {C::CopyImage, {K(Qt::CTRL | Qt::Key_C)}, false},
        {C::CopyPath, {K(Qt::CTRL | Qt::SHIFT | Qt::Key_C)}, false},
        {C::Rename, either(mac, K(Qt::Key_Return), K(Qt::Key_F2)), false},
        {C::MoveToTrash, either(mac, K(Qt::CTRL | Qt::Key_Backspace), K(Qt::Key_Delete)), false},
        {C::DeletePermanently, either(mac, K(Qt::CTRL | Qt::SHIFT | Qt::Key_Backspace), K(Qt::SHIFT | Qt::Key_Delete)), false},
        {C::UndoTrash, {K(Qt::CTRL | Qt::Key_Z)}, false},
        {C::Settings, {K(Qt::CTRL | Qt::Key_Comma)}, false},
        {C::Quit, {K(Qt::Key_Q), K(Qt::CTRL | Qt::Key_Q)}, false}, // Ctrl/⌘+Q: the platforms' own
        {C::Previous, {K(Qt::Key_Left), K(Qt::Key_PageUp)}, true},
        {C::Next, {K(Qt::Key_Right), K(Qt::Key_PageDown)}, true},
        {C::First, {K(Qt::SHIFT | Qt::Key_Left), K(Qt::Key_Home)}, false},
        {C::Last, {K(Qt::SHIFT | Qt::Key_Right), K(Qt::Key_End)}, false},
        {C::ZoomIn, {K(Qt::Key_Plus), K(Qt::Key_Equal), K(Qt::CTRL | Qt::Key_Plus), K(Qt::CTRL | Qt::Key_Equal)}, true},
        {C::ZoomOut, {K(Qt::Key_Minus), K(Qt::CTRL | Qt::Key_Minus)}, true},
        {C::Fit, {K(Qt::Key_0), K(Qt::CTRL | Qt::Key_0)}, false},
        {C::FitWidth, {K(Qt::Key_W)}, false},
        {C::FitHeight, {K(Qt::Key_H)}, false},
        {C::Fill, {K(Qt::Key_X)}, false},
        // The zoom modes together, Actual Size after Fill Window, as in the View menu: the order of the
        // Toolbar tab's buttons not chosen and of the Shortcuts tab (the owner, D-124).
        {C::ActualSize, {K(Qt::Key_1), K(Qt::CTRL | Qt::Key_1)}, false},
        {C::LockZoom, {K(Qt::Key_Z)}, false},
        {C::FullScreen, {K(Qt::Key_F), K(Qt::Key_F11)}, false},
        {C::Minimize, {K(Qt::Key_M)}, false}, // keyboard only, in no menu (D-78)
        {C::Info, {K(Qt::Key_P)}, false},
        {C::InfoBar, {K(Qt::Key_I)}, false},
        {C::GridLines, {}, false}, // their choices as a menu: the toolbar's button, the View menu's (D-135)
        {C::ShowGridLines, {K(Qt::Key_L)}, false}, // a free key (the owner, D-134)
        {C::MoreGridLines, {K(Qt::SHIFT | Qt::Key_L)}, true}, // the owner, D-135
        {C::FewerGridLines, {K(Qt::CTRL | Qt::Key_L)}, true},
        {C::Checkerboard, {K(Qt::Key_B)}, false},
        {C::Gallery, {K(Qt::Key_G)}, false},
        {C::Toolbar, {K(Qt::Key_T)}, false},
        {C::RotateClockwise, {K(Qt::Key_R)}, false},
        {C::RotateCounterclockwise, {K(Qt::SHIFT | Qt::Key_R)}, false},
        {C::FlipHorizontal, {K(Qt::SHIFT | Qt::Key_W)}, false},
        {C::FlipVertical, {K(Qt::SHIFT | Qt::Key_H)}, false},
        {C::ColorPicker, {K(Qt::Key_K)}, false}, // a free key (D-115)
        {C::Magnifier, {K(Qt::Key_Y)}, false},   // a free key (the owner, D-125)
        {C::ExposureUp, {K(Qt::Key_E)}, true},
        {C::ExposureDown, {K(Qt::SHIFT | Qt::Key_E)}, true},
        {C::ExposureReset, {K(Qt::CTRL | Qt::Key_E)}, false},
        {C::ToneMap, {K(Qt::CTRL | Qt::Key_T)}, false}, // T is the toolbar's (the owner, 2026-11-18)
        {C::ClipWarning, {K(Qt::Key_C)}, false},
        {C::PlayPause, {K(Qt::Key_Space)}, false},
        {C::PreviousFrame, {K(Qt::CTRL | Qt::Key_Left)}, true},
        {C::NextFrame, {K(Qt::CTRL | Qt::Key_Right)}, true},
        {C::Slideshow, {K(Qt::Key_S)}, false},
        {C::About, {K(Qt::Key_V)}, false},
        {C::AboutQt, {}, false},
    };
    return table;
}

QString ViewerWindow::commandText(Command command) const
{
    switch (command) {
    case Command::Open: return tr("Open…");
    case Command::OpenRecent: return tr("Open Recent");
    //: Empties the Open Recent list, in the context menu and on the toolbar.
    case Command::ClearRecent: return tr("Clear List");
#if defined(Q_OS_WIN)
    case Command::ShowInFolder: return tr("Show in Explorer");
    case Command::MoveToTrash: return m_settings.confirmTrash ? tr("Move to Recycle Bin…") : tr("Move to Recycle Bin");
    case Command::UndoTrash: return tr("Undo Move to Recycle Bin");
#elif defined(Q_OS_MACOS)
    case Command::ShowInFolder: return tr("Show in Finder");
    case Command::MoveToTrash: return m_settings.confirmTrash ? tr("Move to Trash…") : tr("Move to Trash");
    case Command::UndoTrash: return tr("Undo Move to Trash");
#else
    case Command::ShowInFolder: return tr("Show in File Manager");
    case Command::MoveToTrash: return m_settings.confirmTrash ? tr("Move to Trash…") : tr("Move to Trash");
    case Command::UndoTrash: return tr("Undo Move to Trash");
#endif
    case Command::OpenWith: return tr("Open With");
    case Command::OpenWithOther: return tr("Other Application…");
    case Command::Rename: return tr("Rename…");
    case Command::DeletePermanently: return tr("Delete Permanently…");
    case Command::CopyImage: return tr("Copy Image");
    case Command::CopyPath: return tr("Copy File Path");
    case Command::Settings: return tr("Settings…");
    case Command::Quit: return tr("Quit");
    case Command::Previous: return tr("Previous Image");
    case Command::Next: return tr("Next Image");
    case Command::First: return tr("First Image");
    case Command::Last: return tr("Last Image");
    case Command::ZoomIn: return tr("Zoom In");
    case Command::ZoomOut: return tr("Zoom Out");
    case Command::Fit: return tr("Fit to Window");
    case Command::FitWidth: return tr("Fit to Width");
    case Command::FitHeight: return tr("Fit to Height");
    case Command::Fill: return tr("Fill Window");
    case Command::LockZoom: return tr("Lock Zoom");
    //: "100 %" is a zoom percentage; write the percent sign as your language does.
    case Command::ActualSize: return tr("Actual Size (100 %)");
    case Command::FullScreen: return tr("Full Screen");
    case Command::Minimize: return tr("Minimize");
    case Command::Info: return tr("Information Panel");
    case Command::InfoBar: return tr("Information Bar");
    //: Lines over the image that cut it into equal parts (Settings → Window: "Grid lines").
    case Command::GridLines: return tr("Grid Lines");
    //: Turns the grid lines over the image on and off.
    case Command::ShowGridLines: return tr("Show Grid Lines");
    //: The grid lines: the image cut into more parts (thirds after halves, and so on).
    case Command::MoreGridLines: return tr("More Grid Lines");
    //: The grid lines: the image cut into fewer parts, down to none.
    case Command::FewerGridLines: return tr("Fewer Grid Lines");
    case Command::Checkerboard: return tr("Checkerboard Background");
    case Command::Gallery: return tr("Gallery");
    case Command::Toolbar: return tr("Toolbar");
    // Left and right: shorter, for the toolbar's names too (the owner, D-112).
    case Command::RotateClockwise: return tr("Rotate Right");
    case Command::RotateCounterclockwise: return tr("Rotate Left");
    case Command::FlipHorizontal: return tr("Flip Horizontally");
    case Command::FlipVertical: return tr("Flip Vertically");
    case Command::ColorPicker: return tr("Color Picker");
    //: The round lens that enlarges the image's pixels under the pointer.
    case Command::Magnifier: return tr("Magnifier");
    //: EV: exposure value, photographic stops; ½ EV is half a stop.
    case Command::ExposureUp: return tr("Increase Exposure (+½ EV)");
    //: EV: exposure value, photographic stops; ½ EV is half a stop.
    case Command::ExposureDown: return tr("Decrease Exposure (−½ EV)");
    case Command::ExposureReset: return tr("Reset Exposure");
    case Command::ToneMap: return tr("Tone Mapping (BT.2390)");
    case Command::ClipWarning: return tr("Highlight Altered Pixels");
    //: Space: pauses the running slideshow, otherwise the animation.
    case Command::PlayPause: return tr("Pause");
    case Command::PreviousFrame: return tr("Previous Frame");
    case Command::NextFrame: return tr("Next Frame");
    case Command::Slideshow: return tr("Slideshow");
    case Command::About: return tr("About ImageViewer");
    case Command::AboutQt: return tr("About Qt");
    }
    return {};
}

bool ViewerWindow::currentFileIsShown() const
{
    // Preloading keeps the decode thread busy in the background: that does not matter here.
    return !m_image.path.isEmpty() && currentPath() == m_image.path;
}

bool ViewerWindow::isCommandEnabled(Command command) const
{
    const bool hasImage = m_image.width > 0;
    switch (command) {
    case Command::ShowInFolder:
    case Command::OpenWith:
    case Command::OpenWithOther:
    case Command::CopyPath: return !m_image.path.isEmpty();
    case Command::CopyImage: return hasImage && currentFileIsShown(); // during a copy, the next one waits (copyImage)
    case Command::Rename:
    case Command::MoveToTrash:
    case Command::DeletePermanently: return currentFileIsShown(); // also a file that failed to decode
    case Command::UndoTrash: return !m_trashed.isEmpty();
    case Command::OpenRecent:
    case Command::ClearRecent: return !m_recent.isEmpty();
    case Command::Previous: return hasNeighbour(-1);
    case Command::Next: return hasNeighbour(+1);
    case Command::First:
    case Command::Last: return m_files.size() > 1;
    case Command::Slideshow: return m_slideshow.running() || m_files.size() > 1; // a running one can always be stopped
    case Command::PlayPause: return m_slideshow.running() || m_animation != nullptr; // the slideshow first
    case Command::PreviousFrame:
    case Command::NextFrame: return m_animation != nullptr;
    case Command::ZoomIn:
    case Command::ZoomOut:
    case Command::Fit:
    case Command::FitWidth:
    case Command::FitHeight:
    case Command::Fill:
    case Command::ActualSize:
    case Command::RotateClockwise:
    case Command::RotateCounterclockwise:
    case Command::FlipHorizontal:
    case Command::FlipVertical:
    case Command::ExposureUp:
    case Command::ExposureDown:
    case Command::ExposureReset: return hasImage;
    case Command::ColorPicker: return m_pickerOn || hasImage; // a picker on can always be left
    case Command::Magnifier: return m_magnifier.on() || hasImage; // likewise the magnifier
    case Command::MoreGridLines: return m_settings.gridLines != GridLines::ThirtySeconds;
    case Command::FewerGridLines: return m_settings.gridLines != GridLines::None;
    default: return true;
    }
}

bool ViewerWindow::isCommandChecked(Command command, bool *checkable) const
{
    *checkable = true;
    switch (command) {
    case Command::Fit: return m_fit == FitMode::Window;
    case Command::FitWidth: return m_fit == FitMode::Width;
    case Command::FitHeight: return m_fit == FitMode::Height;
    case Command::Fill: return m_fit == FitMode::Fill;
    case Command::ActualSize: return m_fit == FitMode::Actual;
    case Command::LockZoom: return m_settings.lockZoom;
    case Command::FullScreen: return visibility() == QWindow::FullScreen;
    case Command::Info: return m_settings.showInfo;
    case Command::InfoBar: return infoBarMode() != InfoBarVisibility::Hidden;
    case Command::GridLines: // the button's disc while they show
    case Command::ShowGridLines: return m_settings.gridLines != GridLines::None;
    case Command::Checkerboard: return m_settings.checkerboard;
    case Command::Gallery: return m_settings.showGallery;
    case Command::Toolbar: return m_settings.showToolbar;
    case Command::ToneMap: return m_settings.toneMap;
    case Command::ClipWarning: return m_settings.clipWarning;
    case Command::ColorPicker: return m_pickerOn;
    case Command::Magnifier: return m_magnifier.on();
    case Command::PlayPause: return m_slideshow.running() ? m_slideshow.paused() : m_animationPaused;
    case Command::Slideshow: return m_slideshow.running();
    default: *checkable = false; return false;
    }
}

void ViewerWindow::run(Command command)
{
    // One way in for every command, however it is given (D-85): the same checks, the same work.
    if (isCommandEnabled(command))
        execute(command);
}

void ViewerWindow::execute(Command command)
{
    const QPointF centre = QPointF(deviceSize().width(), deviceSize().height()) / 2.0;
    switch (command) {
    case Command::Open: showOpenDialog(); break;
    case Command::OpenRecent: showRecentMenu(QCursor::pos()); break;
    case Command::ClearRecent:
        editRecentFiles([](QStringList &recent) { recent.clear(); });
        break;
    case Command::ShowInFolder: showInFolder(); break;
    case Command::OpenWith: showOpenWithMenu(QCursor::pos()); break;
    case Command::OpenWithOther: openWithOtherApplication(); break;
    case Command::CopyImage: copyImage(); break;
    case Command::CopyPath: copyPath(); break;
    case Command::Rename: renameFile(); break;
    case Command::MoveToTrash: moveToTrash(); break;
    case Command::DeletePermanently: deletePermanently(); break;
    case Command::UndoTrash: undoTrash(); break;
    case Command::Settings: showSettings(); break;
    case Command::Quit: close(); break;
    case Command::Previous: step(-1); break;
    case Command::Next: step(+1); break;
    case Command::First: goTo(0, 1); break;
    case Command::Last: goTo(int(m_files.size()) - 1, -1); break;
    case Command::ZoomIn: zoomAt(kZoomStep, centre); break;
    case Command::ZoomOut: zoomAt(1.0 / kZoomStep, centre); break;
    case Command::Fit: chooseFit(FitMode::Window); break;
    case Command::FitWidth: chooseFit(FitMode::Width); break;
    case Command::FitHeight: chooseFit(FitMode::Height); break;
    case Command::Fill: chooseFit(FitMode::Fill); break;
    case Command::LockZoom: toggleLockZoom(); break;
    case Command::ActualSize: chooseFit(FitMode::Actual); break;
    case Command::FullScreen: toggleFullScreen(); break;
    case Command::Minimize: minimize(); break;
    case Command::Info: toggleInfo(); break;
    case Command::InfoBar: toggleInfoBar(); break;
    case Command::GridLines: showGridLinesMenu(QCursor::pos()); break;
    case Command::ShowGridLines: toggleGridLines(); break;
    case Command::MoreGridLines: stepGridLines(+1); break;
    case Command::FewerGridLines: stepGridLines(-1); break;
    case Command::Checkerboard: toggleCheckerboard(); break;
    case Command::Gallery: toggleGallery(); break;
    case Command::Toolbar: toggleMainToolbar(); break;
    case Command::RotateClockwise: rotate(1); break;
    case Command::RotateCounterclockwise: rotate(-1); break;
    case Command::FlipHorizontal: flipHorizontal(); break;
    case Command::FlipVertical: flipVertical(); break;
    case Command::ColorPicker: togglePicker(); break;
    case Command::Magnifier: toggleMagnifier(); break;
    case Command::ExposureUp: adjustExposure(0.5f); break;
    case Command::ExposureDown: adjustExposure(-0.5f); break;
    case Command::ExposureReset: resetExposure(); break;
    case Command::ToneMap: toggleToneMap(); break;
    case Command::ClipWarning: toggleClipWarning(); break;
    case Command::PlayPause: m_slideshow.running() ? toggleSlideshowPause() : togglePause(); break;
    case Command::PreviousFrame: stepFrame(-1); break;
    case Command::NextFrame: stepFrame(+1); break;
    case Command::Slideshow: toggleSlideshow(); break;
    case Command::About: showAbout(); break;
    case Command::AboutQt: QMessageBox::aboutQt(nullptr, tr("About Qt")); break;
    }
}

QString ViewerWindow::commandKey(Command command)
{
    return QString::fromLatin1(QMetaEnum::fromType<Command>().valueToKey(int(command)));
}

QList<QKeySequence> ViewerWindow::shortcutsFor(Command command) const
{
    const auto user = m_settings.shortcuts.constFind(commandKey(command));
    if (user != m_settings.shortcuts.cend())
        return *user;
    const auto &table = commands();
    const auto it = std::find_if(table.cbegin(), table.cend(), [command](const CommandInfo &i) { return i.command == command; });
    return it != table.cend() ? it->shortcuts : QList<QKeySequence>();
}

bool ViewerWindow::executeShortcut(QKeyEvent *e)
{
    // Every combination this press stands for on the current keyboard layout, as Qt's own
    // shortcuts see it (on AZERTY the "1" key types "&" and gives 1 with Shift).
    // The key as pressed is tried first: Shift+1 on a US keyboard is "!" before it is "1".
    QList<QKeyCombination> candidates = QKeyMapper::possibleKeys(e);
    candidates.prepend(e->keyCombination());
    for (const QKeyCombination candidate : std::as_const(candidates)) {
        const QKeyCombination pressed = comparableKey(candidate);
        for (const CommandInfo &info : commands()) {
            for (const QKeySequence &shortcut : shortcutsFor(info.command)) {
                if (shortcut.count() != 1 || comparableKey(shortcut[0]) != pressed)
                    continue;
                // Holding a toggle must not flip it back and forth, nor a held Delete trash a folder.
                if (!e->isAutoRepeat() || info.repeats)
                    run(info.command);
                return true;
            }
        }
    }
    return false;
}

QAction *ViewerWindow::addCommand(QMenu *menu, Command command)
{
    QString text = commandText(command);
#ifdef Q_OS_MACOS
    // A space after every label: keep it (the owner, D-97). Qt's macOS style draws a one-key shortcut
    // (V, B) in a field as wide as the font's widest glyph, ending at the menu's edge, while the menu
    // keeps for its shortcuts only the widest one's own width; in a menu of one-key shortcuts the
    // longest label then runs into its key ("About ImageViewerV"). Every label, since which one is
    // the longest depends on the language; in code, not in the translations.
    text += QLatin1Char(' ');
#endif
    QAction *action = menu->addAction(text);
    if (const QList<QKeySequence> shortcuts = shortcutsFor(command); !shortcuts.isEmpty()) {
        action->setShortcuts(shortcuts);
        action->setShortcutVisibleInContextMenu(true);
    }
    bool checkable = false;
    const bool checked = isCommandChecked(command, &checkable);
    action->setCheckable(checkable);
    action->setChecked(checked);
    action->setEnabled(isCommandEnabled(command));
    connect(action, &QAction::triggered, this, [this, command] { m_menuChoice = [this, command] { run(command); }; });
    return action;
}

#ifdef Q_OS_MACOS
namespace {

// Qt names the application menu's About and Settings items itself, in English ("About %1",
// "Preferences..."), through QCoreApplication::translate() in the contexts "QMenuBar" and
// "MAC_APPLICATION_MENU" (qcocoamenuitem.mm): this translator answers with our own translations of
// those two commands, the context menu's, in the language shown (the owner, D-96). Installed after
// the application's catalogs, so asked before them.
class ApplicationMenuTranslator : public QTranslator
{
public:
    QString about;    // "About %1": the application's name, which Qt puts in, as %1
    QString settings; // "Settings…"

    bool isEmpty() const override { return false; }
    QString translate(const char *context, const char *source, const char *, int) const override
    {
        if (qstrcmp(context, "MAC_APPLICATION_MENU") != 0 && qstrcmp(context, "QMenuBar") != 0)
            return {};
        if (qstrcmp(source, "About %1") == 0)
            return about;
        if (qstrcmp(source, "Preferences...") == 0)
            return settings;
        return {};
    }
};

} // namespace
#endif

void ViewerWindow::installApplicationMenu()
{
#ifdef Q_OS_MACOS
    // About ImageViewer and Settings… (⌘,) in the application menu, where Mac users look for them,
    // each with a separator after it, the menu's own (the owner, D-96): the application's menu bar
    // (no parent: every window's), whose one menu Qt moves the actions out of by their roles, and
    // hides once empty. Nothing else changes: the menu bar is no window, so closing the viewer's
    // window still quits. Through run(), once the menu is gone (D-85).
    m_menuBar = std::make_unique<QMenuBar>();
    QMenu *menu = m_menuBar->addMenu(QString());
    m_aboutAction = menu->addAction(QString());
    m_aboutAction->setMenuRole(QAction::AboutRole);
    connect(m_aboutAction, &QAction::triggered, this, [this] { run(Command::About); }, Qt::QueuedConnection);
    m_settingsAction = menu->addAction(QString());
    m_settingsAction->setMenuRole(QAction::PreferencesRole);
    connect(m_settingsAction, &QAction::triggered, this, [this] { run(Command::Settings); }, Qt::QueuedConnection);
    m_menuTranslator = std::make_unique<ApplicationMenuTranslator>();
    translateApplicationMenu();
#endif
}

void ViewerWindow::translateApplicationMenu()
{
#ifdef Q_OS_MACOS
    if (!m_menuTranslator)
        return;
    auto *translator = static_cast<ApplicationMenuTranslator *>(m_menuTranslator.get());
    translator->about = commandText(Command::About).replace(QStringLiteral("ImageViewer"), QStringLiteral("%1"));
    translator->settings = commandText(Command::Settings);
    QCoreApplication::removeTranslator(translator);
    QCoreApplication::installTranslator(translator); // after applyLanguage()'s catalogs: asked first
    // A new text makes Qt name the items again, through the translator.
    m_aboutAction->setText(commandText(Command::About));
    m_settingsAction->setText(commandText(Command::Settings));
#endif
}

void ViewerWindow::showContextMenu(const QPoint &globalPos)
{
    // Grouped like the menus of desktop applications (decision D-30): frequent file actions
    // at the top level, view, image and colour controls in submenus, application last.
    QMenu menu;
    addCommand(&menu, Command::Open);
    fillRecentMenu(menu.addMenu(commandText(Command::OpenRecent)));
    addCommand(&menu, Command::ShowInFolder);
    // The applications are looked up when the submenu opens (a scan of the system's registry).
    QMenu *openWithMenu = menu.addMenu(commandText(Command::OpenWith));
    openWithMenu->setEnabled(isCommandEnabled(Command::OpenWith));
    connect(openWithMenu, &QMenu::aboutToShow, this, [this, openWithMenu] {
        if (openWithMenu->isEmpty())
            fillOpenWithMenu(openWithMenu);
    });
    menu.addSeparator();
    addCommand(&menu, Command::CopyImage);
    addCommand(&menu, Command::CopyPath);
    menu.addSeparator();
    addCommand(&menu, Command::Rename);
    addCommand(&menu, Command::MoveToTrash);
    addCommand(&menu, Command::DeletePermanently);
    addCommand(&menu, Command::UndoTrash);
    menu.addSeparator();

    QMenu *view = menu.addMenu(tr("View"));
    addCommand(view, Command::ZoomIn);
    addCommand(view, Command::ZoomOut);
    addCommand(view, Command::LockZoom);
    addCommand(view, Command::Magnifier); // a closer look, with the zoom's commands (D-125)
    view->addSeparator();
    addCommand(view, Command::Fit);
    addCommand(view, Command::FitWidth);
    addCommand(view, Command::FitHeight);
    addCommand(view, Command::Fill);
    addCommand(view, Command::ActualSize);
    view->addSeparator();
    addCommand(view, Command::FullScreen);
    addCommand(view, Command::Info);
    addCommand(view, Command::InfoBar);
    fillGridLinesMenu(view->addMenu(commandText(Command::GridLines)), true);
    addCommand(view, Command::Checkerboard);
    addCommand(view, Command::Gallery);
    addCommand(view, Command::Toolbar);
    view->addSeparator();
    addCommand(view, Command::Slideshow);

    QMenu *image = menu.addMenu(tr("Image"));
    addCommand(image, Command::RotateCounterclockwise); // left, then right, as on the toolbar
    addCommand(image, Command::RotateClockwise);
    image->addSeparator();
    addCommand(image, Command::FlipHorizontal);
    addCommand(image, Command::FlipVertical);

    //: "&&" is shown as a single "&".
    QMenu *color = menu.addMenu(tr("Color && HDR"));
    addCommand(color, Command::ExposureUp);
    addCommand(color, Command::ExposureDown);
    addCommand(color, Command::ExposureReset);
    color->addSeparator();
    addCommand(color, Command::ToneMap);
    addCommand(color, Command::ClipWarning);
    color->addSeparator();
    addCommand(color, Command::ColorPicker); // a tool of colour (D-115)

    QMenu *go = menu.addMenu(tr("Jump to"));
    addCommand(go, Command::First);
    addCommand(go, Command::Last);
    go->addSeparator();
    addCommand(go, Command::Previous);
    addCommand(go, Command::Next);
    go->addSeparator();
    addCommand(go, Command::PlayPause);
    addCommand(go, Command::PreviousFrame);
    addCommand(go, Command::NextFrame);

    menu.addSeparator();
    addCommand(&menu, Command::Settings);
    QMenu *help = menu.addMenu(tr("Help"));
    addCommand(help, Command::About);
    addCommand(help, Command::AboutQt);
    menu.addSeparator();
    addCommand(&menu, Command::Quit);

    makeTransient(menu, this);
    cancelPress(); // the menu takes the release of a left press held meanwhile
    m_menuChoice = nullptr;
    menu.exec(globalPos);
    // What was chosen runs once the menu is gone, from the event loop, as a key's command does
    // (D-85): run from inside the menu's own events, a dialog lost the focus on macOS.
    if (std::function<void()> choice = std::exchange(m_menuChoice, nullptr))
        QMetaObject::invokeMethod(this, std::move(choice), Qt::QueuedConnection);
}

void ViewerWindow::fillRecentMenu(QMenu *menu)
{
    // The one list of both menus, the context menu's submenu and the toolbar's (D-125), read when
    // either opens: with the files other instances opened meanwhile.
    m_recent = loadRecentFiles();
    menu->setToolTipsVisible(true);
    // Not checked for existence here (a network path can take seconds): openFile() reports
    // a missing file and drops it from the list.
    for (const QString &file : std::as_const(m_recent)) {
        QString label = displayFileName(QFileInfo(file).fileName());
        label.replace(QLatin1Char('&'), QStringLiteral("&&")); // not a mnemonic
        QAction *action = menu->addAction(label);
        // A file name is never markup: Qt would render "<font size=7>…" in a plain tooltip.
        action->setToolTip(QStringLiteral("<p style='white-space:pre'>%1</p>")
                               .arg(displayFileName(QDir::toNativeSeparators(file)).toHtmlEscaped()));
        connect(action, &QAction::triggered, this, [this, file] { m_menuChoice = [this, file] { openFile(file); }; });
    }
    if (!menu->isEmpty())
        menu->addSeparator();
    addCommand(menu, Command::ClearRecent);
}

void ViewerWindow::showRecentMenu(const QPoint &globalPos)
{
    // The context menu's Open Recent as a menu of its own: the toolbar's button, or its command's key.
    QMenu menu;
    fillRecentMenu(&menu);
    makeTransient(menu, this);
    cancelPress();
    m_menuChoice = nullptr;
    menu.exec(globalPos);
    if (std::function<void()> choice = std::exchange(m_menuChoice, nullptr))
        QMetaObject::invokeMethod(this, std::move(choice), Qt::QueuedConnection);
}

void ViewerWindow::showOpenDialog()
{
    QStringList patterns;
    for (const QString &suffix : supportedSuffixes())
        patterns << QStringLiteral("*.") + suffix;
    //: File dialog filters: keep "%1", ";;" and "(*)" exactly.
    const QString filter = tr("Images (%1);;All files (*)").arg(patterns.join(QLatin1Char(' ')));
    QString start = !m_image.path.isEmpty() ? QFileInfo(m_image.path).absolutePath() : m_lastDirectory;
    if (start.isEmpty() || !QFileInfo(start).isDir())
        start = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QFileDialog dialog(nullptr, tr("Open Image"), start, filter);
    dialog.setFileMode(QFileDialog::ExistingFile);
    makeTransient(dialog, this);
    if (dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty())
        openFile(dialog.selectedFiles().constFirst());
}

void ViewerWindow::toggleInfoBar()
{
    // Like P for the panel, a switch (Settings::showInfoBar); how it shows when on is one choice
    // for a window and full screen (D-113).
    savePreference([show = !m_settings.showInfoBar](Settings &s) { s.showInfoBar = show; });
    if (infoBarMode() == InfoBarVisibility::Hover) { // shown now, then hidden as on hover
        setPointerAtTop(true);
        setPointerAtTop(false);
    }
    updateInfoBar();
    requestUpdate();
}

void ViewerWindow::toggleGridLines()
{
    // On and off, as the checkerboard (the owner, D-134): off, the parts chosen are kept; on, they come
    // back, Thirds the first time (Settings::gridLinesLast).
    setGridLines(m_settings.gridLines == GridLines::None ? m_settings.gridLinesLast : GridLines::None, true);
}

void ViewerWindow::stepGridLines(int step)
{
    // Through the Settings' list, in its order of more parts, and no further than its ends (the owner,
    // D-135): Shift+L from none to halves and on to thirty-seconds, Ctrl+L back down to none.
    const int lines = std::clamp(int(m_settings.gridLines) + step, int(GridLines::None), int(GridLines::ThirtySeconds));
    setGridLines(GridLines(lines), true);
}

void ViewerWindow::setGridLines(GridLines lines, bool notice)
{
    // What L turns on next follows every choice but none (D-134).
    savePreference([lines](Settings &s) {
        if (s.gridLines != GridLines::None && lines == GridLines::None)
            s.gridLinesLast = s.gridLines;
        s.gridLines = lines;
        if (lines != GridLines::None)
            s.gridLinesLast = lines;
    });
    if (notice) // from the keyboard, which shows nothing of the choice otherwise
        //: A notice after L, Shift+L or Ctrl+L. %1 is the choice, e.g. "Thirds" or "None".
        showNotice(tr("Grid lines: %1").arg(gridLinesName(lines)));
    requestUpdate();
}

void ViewerWindow::fillGridLinesMenu(QMenu *menu, bool withCommands)
{
    // The Settings' choices, the one shown ticked (the owner, D-135); in the View menu also the keys'
    // commands, there with their keys.
    auto *choices = new QActionGroup(menu);
    for (int choice = int(GridLines::None); choice <= int(GridLines::ThirtySeconds); ++choice) {
        const auto lines = GridLines(choice);
        QAction *action = menu->addAction(gridLinesName(lines));
        action->setCheckable(true);
        action->setChecked(lines == m_settings.gridLines);
        choices->addAction(action);
        connect(action, &QAction::triggered, this, [this, lines] { m_menuChoice = [this, lines] { setGridLines(lines, false); }; });
    }
    if (!withCommands)
        return;
    menu->addSeparator();
    addCommand(menu, Command::ShowGridLines);
    addCommand(menu, Command::MoreGridLines);
    addCommand(menu, Command::FewerGridLines);
}

void ViewerWindow::showGridLinesMenu(const QPoint &globalPos)
{
    // The choices as a menu of their own: the toolbar's button.
    QMenu menu;
    fillGridLinesMenu(&menu, false);
    makeTransient(menu, this);
    cancelPress();
    m_menuChoice = nullptr;
    menu.exec(globalPos);
    if (std::function<void()> choice = std::exchange(m_menuChoice, nullptr))
        QMetaObject::invokeMethod(this, std::move(choice), Qt::QueuedConnection);
}

void ViewerWindow::toggleCheckerboard()
{
    savePreference([on = !m_settings.checkerboard](Settings &s) { s.checkerboard = on; });
    requestUpdate();
}

void ViewerWindow::toggleLockZoom()
{
    const bool on = !m_settings.lockZoom;
    savePreference([on](Settings &s) { s.lockZoom = on; });
    showNotice(on ? tr("Zoom locked: the next images keep it") : tr("Zoom unlocked"));
}

void ViewerWindow::showSettings()
{
    SettingsDialog dialog(m_settings, [this] {
        QList<ShortcutCommand> list;
        for (const CommandInfo &info : commands()) {
            QString name = commandText(info.command);
            // Outside their submenu, "Clear List" and "Other Application…" need its title.
            if (info.command == Command::ClearRecent)
                name = commandText(Command::OpenRecent) + QStringLiteral(" › ") + name;
            else if (info.command == Command::OpenWithOther)
                name = commandText(Command::OpenWith) + QStringLiteral(" › ") + name;
            list.append({commandKey(info.command), name, info.shortcuts, glyphFor(info.command), buttonName(info.command)});
        }
        return list;
    });
    makeTransient(dialog, this);
    // Apply and OK both deliver the values here; Cancel keeps whatever Apply already applied.
    connect(&dialog, &SettingsDialog::applied, this, &ViewerWindow::applySettings);
    dialog.exec();
}

void ViewerWindow::showAbout()
{
    QDialog dialog;
    dialog.setWindowTitle(tr("About ImageViewer"));
    // What the Settings' About tab shows too, from the same place (D-130).
    auto *layout = new QVBoxLayout(&dialog);
    const int side = aboutMargin(AboutPlace::Dialog); // as much room at the logo's side as beside it (D-131)
    layout->setContentsMargins(side, side, side, 16);
    layout->addWidget(aboutPanel(AboutPlace::Dialog));
    layout->addSpacing(8);
    auto *buttons = new QDialogButtonBox;
    QPushButton *ok = buttons->addButton(tr("OK"), QDialogButtonBox::AcceptRole);
    connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    ok->setDefault(true);
    layout->addWidget(buttons);
    makeTransient(dialog, this);
    ok->setFocus(); // not the first button in the chain, which Space would press
    dialog.exec();
}
