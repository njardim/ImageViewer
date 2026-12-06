// ViewerWindow, part 12: the A/B comparison (D-138, D-140), a module of its own. Built only with the
// CMake option IMAGEVIEWER_COMPARISON; every point where the rest of the window meets it is marked
// "A/B comparison (D-140)". The image open is A; B is chosen with Ctrl+B and follows A by name
// (Comparison::counterpart()). B is decoded through A's path (the decode thread, the worker processes,
// DecodeMemory) and kept in the preload cache beside A (retained()); the screen changes a pair at a time,
// once the new A and its B are both ready. Its commands and menu, the wipe's divider, the labels at the
// window's top corners and the difference's legend, B in the frame (Renderer::Frame::second), and the color
// picker and the information panel on B.
#include "viewer.h"

#include "formats.h"
#include "folder.h"

#include <QActionGroup>
#include <QCursor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QLocale>
#include <QLoggingCategory>
#include <QMenu>
#include <QPainter>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <utility>

// The comparison turned on and off, its mode, B chosen and shown, the divider: the tests read it.
Q_LOGGING_CATEGORY(lcComparison, "imageviewer.comparison", QtWarningMsg)

namespace {
constexpr int kRelistMs = 1000;         // B's folder listed again, at most once a second, when a name is missing
constexpr double kHandleRadius = 14.0;  // the divider's round handle, logical pixels
constexpr double kDividerReach = 4.0;   // logical pixels around the line and the handle that take a press
constexpr double kLabelPaddingX = 14.0; // as the information bar's
constexpr double kLabelPaddingY = 6.0;
constexpr double kSwatch = 12.0;        // the legend's colour squares, logical pixels

const char *modeName(Comparison::Mode mode)
{
    switch (mode) {
    case Comparison::Mode::Wipe: return "wipe";
    case Comparison::Mode::Toggle: return "toggle";
    case Comparison::Mode::SideBySide: return "side by side";
    case Comparison::Mode::Difference: return "difference";
    }
    return "";
}

Comparison::Mode modeOf(ViewerWindow::Command command)
{
    switch (command) {
    case ViewerWindow::Command::CompareToggle: return Comparison::Mode::Toggle;
    case ViewerWindow::Command::CompareSideBySide: return Comparison::Mode::SideBySide;
    case ViewerWindow::Command::CompareDifference: return Comparison::Mode::Difference;
    default: return Comparison::Mode::Wipe;
    }
}
} // namespace

bool ViewerWindow::isComparisonCommand(Command command)
{
    switch (command) {
    case Command::Comparison:
    case Command::Compare:
    case Command::CompareWipe:
    case Command::CompareToggle:
    case Command::CompareSideBySide:
    case Command::CompareDifference:
    case Command::LoadComparisonA:
    case Command::LoadComparisonB:
    case Command::SwapComparison: return true;
    default: return false;
    }
}

QString ViewerWindow::comparisonCommandText(Command command) const
{
    switch (command) {
    //: The A/B comparison's menu and toolbar button: the image open (A) beside another (B).
    case Command::Comparison: return tr("A/B Comparison");
    //: Turns the A/B comparison on and off.
    case Command::Compare: return tr("Show Comparison");
    //: The A/B comparison's mode: a divider dragged across the image, A on one side, B on the other.
    case Command::CompareWipe: return tr("Wipe");
    //: The A/B comparison's mode: A and B in the same place, one at a time.
    case Command::CompareToggle: return tr("Toggle");
    //: The A/B comparison's mode: A and B each in one half of the window.
    case Command::CompareSideBySide: return tr("Side by Side");
    //: The A/B comparison's mode: a map of the colour difference between A and B.
    case Command::CompareDifference: return tr("Difference");
    case Command::LoadComparisonA: return tr("Load Image A…");
    case Command::LoadComparisonB: return tr("Load Image B…");
    case Command::SwapComparison: return tr("Swap A and B");
    default: return {};
    }
}

bool ViewerWindow::isComparisonCommandEnabled(Command command) const
{
    const bool hasImage = m_image.width > 0;
    switch (command) {
    case Command::Compare: return m_comparison.on() || hasImage; // one on can always be turned off
    case Command::LoadComparisonA: return true;                    // with no image, as Open
    case Command::SwapComparison: return m_comparison.on();
    default: return hasImage; // its menu, its modes, B
    }
}

bool ViewerWindow::isComparisonCommandChecked(Command command) const
{
    switch (command) {
    case Command::Comparison: // the toolbar button's disc while it is on
    case Command::Compare: return m_comparison.on();
    default: return m_comparison.mode() == modeOf(command); // the mode chosen, on or off, as Grid Lines'
    }
}

void ViewerWindow::executeComparison(Command command)
{
    switch (command) {
    case Command::Comparison: showComparisonMenu(QCursor::pos(screen())); break;
    case Command::Compare: setComparisonOn(!m_comparison.on()); break;
    case Command::CompareWipe:
    case Command::CompareToggle:
    case Command::CompareSideBySide:
    case Command::CompareDifference: setComparisonMode(modeOf(command)); break;
    case Command::LoadComparisonA: loadComparisonImage(false); break;
    case Command::LoadComparisonB: loadComparisonImage(true); break;
    case Command::SwapComparison:
        m_comparison.swap();
        qCInfo(lcComparison) << "swapped" << m_comparison.swapped();
        clampPan(); // side by side: A's half moves
        updateCursor();
        updateOverlay();
        requestUpdate();
        break;
    default: break;
    }
}

void ViewerWindow::fillComparisonMenu(QMenu *menu)
{
    // On and off; its modes, the one chosen ticked; the swap; loading A and B.
    addCommand(menu, Command::Compare);
    menu->addSeparator();
    auto *modes = new QActionGroup(menu);
    for (const Command command : {Command::CompareWipe, Command::CompareToggle, Command::CompareSideBySide,
                                  Command::CompareDifference})
        modes->addAction(addCommand(menu, command));
    menu->addSeparator();
    addCommand(menu, Command::SwapComparison);
    menu->addSeparator();
    addCommand(menu, Command::LoadComparisonA);
    addCommand(menu, Command::LoadComparisonB);
}

void ViewerWindow::showComparisonMenu(const QPoint &globalPos)
{
    QMenu menu; // the toolbar's button
    fillComparisonMenu(&menu);
    popUpMenu(menu, globalPos);
}

void ViewerWindow::setComparisonOn(bool on)
{
    if (on == m_comparison.on())
        return;
    if (on && m_comparison.chosen().isEmpty()) {
        loadComparisonImage(true); // no B yet: its dialog, which turns the comparison on (D-140)
        return;
    }
    m_comparison.setOn(on);
    qCInfo(lcComparison) << (on ? "comparison on" : "comparison off") << modeName(m_comparison.mode());
    if (!on) {
        // B's pixels go; its path stays for the session (D-140). An A held for its B shows now.
        clearSecond();
        m_dividerDrag = false;
        forgetSecondFolder();
        if (std::optional<WaitingImage> held = std::exchange(m_firstWaiting, std::nullopt);
            held && held->image.path == currentPath())
            showImage(std::move(held->image), held->limit);
    }
    clampPan(); // side by side lays the image out in half the window
    updateCursor();
    updateOverlay();
    scheduleWork(); // B decoded, or the cache's list without it
    requestUpdate();
}

void ViewerWindow::setComparisonMode(Comparison::Mode mode)
{
    if (mode != m_comparison.mode()) {
        m_comparison.setMode(mode);
        qCInfo(lcComparison) << "mode" << modeName(mode);
        clampPan();
        updateCursor();
        updateOverlay();
        requestUpdate();
    }
    if (!m_comparison.on())
        setComparisonOn(true); // a mode chosen shows it
}

void ViewerWindow::loadComparisonImage(bool second, const QString &forA)
{
    // Ctrl+B with an image open; Ctrl+A at any time, as Open, then B's dialog when none is chosen. Either
    // turns the comparison on (D-140). B's names are learnt against A: the image open, or the one just
    // chosen with Ctrl+A (forA), which may not be decoded yet.
    const QString a = forA.isEmpty() ? m_image.path : forA;
    if (second && a.isEmpty())
        return;
    QString start;
    if (second && !m_comparison.chosen().isEmpty())
        start = m_comparison.pairing().folder; // where the last B was
    else if (!a.isEmpty())
        start = QFileInfo(a).absolutePath();
    else
        start = m_lastDirectory;
    const QString path = chooseImageFile(second ? tr("Load Image B") : tr("Load Image A"), start);
    if (path.isEmpty())
        return;
    if (!second) {
        openFile(path); // its folder, as Open; B follows it by name
        if (m_comparison.chosen().isEmpty())
            QMetaObject::invokeMethod(this, [this, path] { loadComparisonImage(true, path); }, Qt::QueuedConnection);
        else
            setComparisonOn(true);
        return;
    }
    m_comparison.choose(a, path);
    qCInfo(lcComparison).noquote() << "B chosen:" << QFileInfo(path).fileName()
                                   << (m_comparison.pairing().follows ? "follows A" : "stays");
    forgetSecondFolder(); // listed again: the folder may be another
    clearSecond();
    if (!m_comparison.on())
        setComparisonOn(true);
    else {
        updateOverlay();
        scheduleWork();
        requestUpdate();
    }
}

QString ViewerWindow::secondPathFor(const QString &aPath) const
{
    if (aPath.isEmpty() || m_comparison.chosen().isEmpty())
        return {};
    if (!m_comparison.pairing().follows)
        return m_comparison.chosen(); // a reference: the same B for every A
    // By B's folder's names as last listed (listSecondFolder()); none while it is being listed.
    return secondListed() ? m_comparison.counterpart(aPath, m_secondNames) : QString();
}

bool ViewerWindow::secondListed() const
{
    return !m_comparison.pairing().follows || m_secondFolder == m_comparison.pairing().folder;
}

void ViewerWindow::listSecondFolder()
{
    // Off the interface's thread, as the folder's own listing (a network share answers in milliseconds);
    // scheduleComparison() holds the screen meanwhile.
    if (m_secondListing)
        return;
    m_secondListing = true;
    const QString folder = m_comparison.pairing().folder;
    QStringList patterns;
    for (const QString &suffix : supportedSuffixes())
        patterns << QStringLiteral("*.") + suffix;
    const quint64 generation = ++m_secondListingGeneration;
    QtConcurrent::run([folder, patterns] {
        return QDir(folder).entryList(patterns, QDir::Files | QDir::Readable, QDir::Name);
    }).then(this, [this, folder, generation](QStringList names) {
        if (generation != m_secondListingGeneration) // turned off, or another B chosen, meanwhile
            return;
        m_secondListing = false;
        m_secondNames = std::move(names);
        m_secondFolder = folder;
        m_secondListed.start();
        updateOverlay(); // the labels
        scheduleWork();
    });
}

void ViewerWindow::forgetSecondFolder()
{
    ++m_secondListingGeneration; // a listing under way is dropped when it arrives
    m_secondListing = false;
    m_secondFolder.clear();
    m_secondNames.clear();
}

QStringList ViewerWindow::comparedNeighbourhood() const
{
    // A, its B, then each neighbour and its B (D-140): with preloading off, A and B alone.
    const QStringList images = m_settings.preload ? neighbourhood() : QStringList{currentPath()};
    QStringList paths;
    for (const QString &a : images) {
        if (a.isEmpty())
            continue;
        if (!paths.contains(a))
            paths << a;
        if (const QString b = secondPathFor(a); !b.isEmpty() && !paths.contains(b))
            paths << b;
    }
    return paths;
}

bool ViewerWindow::secondReady(const QString &bPath)
{
    if (bPath.isEmpty())
        return true; // no B: A shows with the sign
    const int limit = textureLimit(bPath);
    if (m_second.path == bPath && m_secondLimit == limit && !m_secondStale)
        return true; // on screen (or failed: not decoded again until the user comes back to it)
    if (m_secondWaiting && m_secondWaiting->path == bPath)
        return true;
    if (std::optional<Image> cached = m_cache.find(bPath, limit)) {
        m_secondWaiting = std::move(*cached);
        return true;
    }
    return false;
}

bool ViewerWindow::scheduleComparison()
{
    if (!m_comparison.on())
        return false;
    const QString a = currentPath();
    if (a.isEmpty())
        return false;
    // B's folder listed first, and again (at most once a second) when A's name is missing there: a
    // batch may still be being written. The screen keeps its pair meanwhile.
    if (!secondListed()
        || (m_comparison.pairing().follows && secondPathFor(a).isEmpty() && m_secondListed.hasExpired(kRelistMs))) {
        listSecondFolder();
        return true;
    }
    const QString b = secondPathFor(a);
    // What waits for a pair no longer wanted goes (the user moved on).
    if (m_firstWaiting && m_firstWaiting->image.path != a)
        m_firstWaiting.reset();
    if (m_secondWaiting && m_secondWaiting->path != b)
        m_secondWaiting.reset();
    if (!secondReady(b)) {
        // B first: the image on screen stays until the new A and its B are both ready. A decode of
        // another file (a neighbour, an image left) is stopped where it can be; A's own runs on.
        if (!m_decodeBusy)
            startDecode(b, textureLimit(b), 0);
        else if (m_jobPath != b && m_jobPath != a)
            m_jobCancel->store(true, std::memory_order_relaxed);
        return true;
    }
    if (m_firstWaiting && m_firstWaiting->image.path == a) { // A was ready first: the pair shows now
        WaitingImage held = std::move(*m_firstWaiting);
        m_firstWaiting.reset();
        showImage(std::move(held.image), held.limit);
    } else if (m_image.path == a && !needsDisplay(a, textureLimit(a))
               && (m_second.path != b || m_secondStale || (b.isEmpty() && m_second.width > 0))) {
        showSecond(); // A on screen, its B arrived (turned on, chosen anew, a lost device)
    }
    return false;
}

void ViewerWindow::secondDecoded(const Image &image, int limit)
{
    if (!m_comparison.on() || image.overPixelLimit)
        return;
    const QString b = secondPathFor(currentPath());
    if (b.isEmpty() || image.path != b || limit != textureLimit(b))
        return;
    m_secondWaiting = image; // the pixels are shared, not copied
}

bool ViewerWindow::holdForSecond(Image &image, int limit)
{
    // Only a new A that decoded: the same file again (a smaller texture, a lost device, the window's
    // SVG) and an error show at once.
    if (!m_comparison.on() || image.path == m_image.path || !image.isValid())
        return false;
    if (secondListed() && secondReady(secondPathFor(image.path)))
        return false; // (B's folder still being listed: A waits for it)
    m_firstWaiting = WaitingImage{std::move(image), limit};
    qCInfo(lcComparison).noquote() << "A waits for its B:" << QFileInfo(m_firstWaiting->image.path).fileName();
    return true;
}

void ViewerWindow::showSecond()
{
    if (!m_comparison.on() || m_image.path.isEmpty() || !secondListed())
        return; // (B's folder being listed: scheduleComparison() shows B once it is)
    const QString b = secondPathFor(m_image.path);
    if (b.isEmpty()) { // no counterpart: A with the sign "no B"
        if (!m_second.path.isEmpty() || m_secondWaiting)
            clearSecond();
        updateOverlay();
        return;
    }
    const int limit = textureLimit(b);
    if (m_second.path == b && m_secondLimit == limit && !m_secondStale)
        return;
    std::optional<Image> image;
    if (m_secondWaiting && m_secondWaiting->path == b)
        image = std::exchange(m_secondWaiting, std::nullopt);
    else if (std::optional<Image> cached = m_cache.find(b, limit))
        image = std::move(cached);
    if (!image)
        return; // being decoded: scheduleComparison() shows it
    m_secondWaiting.reset();
    if (image->isValid()) {
        m_renderer.setSecondImage(image->pixels, QSize(image->width, image->height));
        if (!m_pickerOn) // the cache keeps them, as A's; the window only while the color picker reads them
            image->pixels.reset();
    } else {
        m_renderer.clearSecondImage();
        image->pixels.reset();
    }
    m_second = std::move(*image);
    m_secondLimit = limit;
    m_secondStale = false;
    qCInfo(lcComparison).noquote() << "B shown:" << QFileInfo(m_second.path).fileName()
                                   << (m_second.error.isEmpty() ? QStringLiteral("%1x%2").arg(m_second.width).arg(m_second.height)
                                                                : m_second.error);
    clampPan(); // 100 % may have changed with it (comparisonUnit())
    updateOverlay();
    requestUpdate();
}

void ViewerWindow::clearSecond()
{
    m_renderer.clearSecondImage();
    m_second = Image();
    m_secondLimit = 0;
    m_secondStale = false;
    m_secondWaiting.reset();
}

bool ViewerWindow::secondShown() const
{
    return m_comparison.on() && m_image.width > 0 && m_second.width > 0 && m_second.error.isEmpty()
           && m_second.path == secondPathFor(m_image.path);
}

void ViewerWindow::checkSecondUpload()
{
    if (!m_renderer.takeSecondImageUploadFailure() || m_second.width <= 0)
        return;
    // Rare: B is decoded once the renderer exists, within its texture limit (D-140).
    m_second.error = tr("The GPU did not accept the image.");
    m_second.pixels.reset();
    m_renderer.clearSecondImage();
    qCInfo(lcComparison) << "B refused by the GPU";
    updateOverlay();
    requestUpdate();
}

double ViewerWindow::comparisonUnit() const
{
    // Never through naturalZoom(), which this scales.
    if (!m_comparison.on() || m_image.width <= 0 || m_second.width <= 0 || !m_second.error.isEmpty())
        return 1.0;
    const QSizeF a = displayedImageSize() * (m_image.vector ? sourceScale() : 1.0);
    QSizeF b(m_second.width, m_second.height);
    if (m_quarterTurns % 2)
        b.transpose();
    if (m_second.vector && m_second.documentScale > 0.0)
        b /= m_second.documentScale; // an SVG's own size, as A's
    return Comparison::unitFactor(a, b);
}

QSizeF ViewerWindow::orientedSecondSize() const
{
    const QSizeF b(m_second.width, m_second.height);
    return (m_quarterTurns % 2) ? b.transposed() : b;
}

Comparison::Layout ViewerWindow::comparisonLayout(const QRectF &aRect) const
{
    Comparison::Layout layout = m_comparison.layout(aRect, orientedSecondSize(), deviceSize());
    // Whole device pixels, as A's: equal sizes land texel on texel.
    layout.b.moveTopLeft(QPointF(std::round(layout.b.left()), std::round(layout.b.top())));
    return layout;
}

void ViewerWindow::placeComparison(Renderer::Frame *frame) const
{
    if (m_comparison.on())
        frame->overlayRects[Renderer::ComparisonLayer] = comparisonLabelsRect();
    if (!secondShown() || frame->imageRect.isEmpty())
        return;
    const Comparison::Layout layout = comparisonLayout(frame->imageRect);
    const double dpr = devicePixelRatio();
    frame->second = true;
    frame->secondRect = layout.b;
    frame->firstClip = layout.clipA;
    frame->secondClip = layout.clipB;
    frame->difference = layout.difference;
    // B's own zoom: without interpolation from 200 %, or at exactly 100 % (D-P09); never an SVG's.
    const double bScale = layout.b.width() / orientedSecondSize().width();
    frame->secondNearest = !m_second.vector && (bScale >= 2.0 || std::abs(bScale - 1.0) < 1e-6);
    frame->secondContentPeak = m_second.maxComponent;
    frame->secondContentLuminancePeak = m_second.maxLuminance;
    frame->secondAbsoluteLuminance = m_second.colour.isAbsolute();
    if (m_settings.checkerboard && m_second.hasAlpha) { // cells of 8 logical pixels, as A's
        const double cell = 8.0 * dpr;
        frame->secondCheckerCells[0] = float(m_second.width * bScale / cell);
        frame->secondCheckerCells[1] = float(m_second.height * bScale / cell);
    }
    // The wipe's divider with its handle at the window's middle; side by side, a line where the halves meet.
    const double divider = layout.dividerX >= 0.0 ? layout.dividerX : layout.border;
    if (divider >= 0.0) {
        frame->dividerX = divider;
        frame->dividerWidth = float(std::round(2.0 * dpr));
        frame->dividerGrey = float(Settings::kPanelValueGrey) / 255.0f; // the panels' text grey (D-49)
        frame->dividerOpacity = float(m_settings.textOpacity) / 100.0f;
        frame->dividerLine = float(std::max(1.0, std::round(dpr)));
        frame->dividerHandle = layout.dividerX >= 0.0 ? float(std::round(kHandleRadius * dpr)) : 0.0f;
        frame->dividerHandleY = float(std::round(deviceSize().height() / 2.0));
    }
    // The color picker's loupe reads B under the pointer (D-140).
    if (m_pickerOn && m_pointerIn && Comparison::imageAt(layout, m_pointer * dpr) == 'B') {
        Renderer::Frame b = *frame;
        b.imageRect = layout.b;
        const QPointF uv = Renderer::textureCoordinates(b, m_pointer * dpr);
        frame->loupeOnSecond = true;
        frame->loupeTexel = QPoint(int(std::floor(uv.x() * m_second.width)), int(std::floor(uv.y() * m_second.height)));
    }
}

void ViewerWindow::fillSecondStage(Renderer::Frame *frame) const
{
    // What the output stage needs of B: the brighter of the two sets the EETF's source (D-140).
    if (!secondShown())
        return;
    frame->second = true;
    frame->secondContentPeak = m_second.maxComponent;
    frame->secondContentLuminancePeak = m_second.maxLuminance;
    frame->secondAbsoluteLuminance = m_second.colour.isAbsolute();
}

QRectF ViewerWindow::comparisonLabelsRect() const
{
    if (!m_comparison.on() || m_comparisonLabelsSize.isEmpty())
        return {};
    // Across the window's top, below the toolbar; below the information bar where it is shown over them.
    const double dpr = devicePixelRatio();
    const double margin = kEdgeMargin * dpr;
    double top = std::round((kEdgeMargin + mainToolbarReserve()) * dpr);
    if (const QRectF bar = infoBarRect(); !bar.isEmpty())
        top = std::max(top, bar.bottom() + margin);
    return QRectF(QPointF(std::round(margin), top), QSizeF(m_comparisonLabelsSize));
}

void ViewerWindow::updateComparisonLabels()
{
    if (!m_rendererReady)
        return;
    const QLocale locale;
    const QString dot = QStringLiteral(" · ");
    // "A · name" and "B · name" at the window's top corners, where each shows (A at the left unless
    // swapped); toggling, the one on screen alone; the difference's legend under the left one.
    QString left, right;
    const bool comparing = m_comparison.on() && !m_image.path.isEmpty();
    if (comparing) {
        const QString a = QStringLiteral("A") + dot + displayFileName(QFileInfo(m_image.path).fileName());
        const QString bPath = secondPathFor(m_image.path);
        QString b = QStringLiteral("B");
        if (!secondListed())
            ; // its folder still being listed
        else if (bPath.isEmpty())
            //: The A/B comparison's label when the image open (A) has no image B of its name.
            b += dot + tr("no image with this name");
        else
            b += dot + displayFileName(QFileInfo(bPath).fileName());
        if (m_second.path == bPath && !bPath.isEmpty() && !m_second.error.isEmpty())
            b += dot + m_second.error;
        const bool swapped = m_comparison.swapped();
        if (m_comparison.mode() == Comparison::Mode::Toggle) {
            left = swapped ? b : a;
        } else {
            left = swapped && m_comparison.mode() != Comparison::Mode::Difference ? b : a;
            right = swapped && m_comparison.mode() != Comparison::Mode::Difference ? a : b;
        }
    }
    const bool legend = comparing && m_comparison.mode() == Comparison::Mode::Difference;
    const qreal dpr = devicePixelRatio();
    const QFont font = QGuiApplication::font();
    const QString key = left.isEmpty() ? QString()
                                       : QStringList{left, right, legend ? QStringLiteral("legend") : QString()}.join(QChar(0x1f))
                                             + QStringLiteral("|%1|%2|%3|%4|%5|%6|%7")
                                                   .arg(m_settings.backgroundOpacity)
                                                   .arg(m_settings.textOpacity)
                                                   .arg(m_settings.overlayOutline)
                                                   .arg(width())
                                                   .arg(dpr)
                                                   .arg(int(QGuiApplication::layoutDirection()))
                                                   .arg(font.key());
    if (key == m_comparisonLabelsKey)
        return;
    m_comparisonLabelsKey = key;
    if (!key.isEmpty())
        qCInfo(lcComparison).noquote() << "labels:" << left << "|" << right << (legend ? "| legend" : "");
    if (key.isEmpty()) {
        m_comparisonLabelsSize = {};
        m_renderer.setOverlay(Renderer::ComparisonLayer, QImage());
        requestUpdate();
        return;
    }

    const QFontMetricsF metrics(font);
    const double rowHeight = std::ceil(metrics.height() + 2 * kLabelPaddingY);
    const double span = std::max(120.0, width() - 2.0 * kEdgeMargin); // the layer: the window's width
    const double room = std::max(60.0, (span - kEdgeMargin) / (right.isEmpty() ? 1.0 : 2.0) - 2 * kLabelPaddingX);
    const auto fitted = [&](const QString &text) { return isolated(metrics.elidedText(text, Qt::ElideMiddle, room)); };
    left = fitted(left);
    if (!right.isEmpty())
        right = fitted(right);

    // The legend: "ΔE_ITP" (ITU-R BT.2124's name, D-59) and each band's colour with its lower end.
    QStringList captions = {locale.toString(0), QStringLiteral("< ") + locale.toString(1)};
    for (std::size_t i = 0; i < Comparison::kBandEdges.size(); ++i)
        captions << locale.toString(Comparison::kBandEdges[i], 'f', 0)
                        + (i + 1 == Comparison::kBandEdges.size() ? QStringLiteral("+") : QString());
    const QString title = QStringLiteral("ΔE") + QChar(0x2009) + QStringLiteral("ITP");
    double legendWidth = 0.0;
    if (legend) {
        legendWidth = 2 * kLabelPaddingX + metrics.horizontalAdvance(title);
        for (const QString &caption : std::as_const(captions))
            legendWidth += kEdgeMargin / 2.0 + kSwatch + 4.0 + metrics.horizontalAdvance(caption);
        legendWidth = std::ceil(legendWidth);
    }
    const double height = rowHeight + (legend ? kEdgeMargin / 2.0 + rowHeight : 0.0);

    QImage image = overlayCanvas(QSizeF(span, height), dpr);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font);
    const QColor ink = m_settings.panelText(Settings::kPanelValueGrey);
    const auto panel = [&](const QRectF &rect) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_settings.panelBackground());
        painter.drawRoundedRect(rect, kPanelRadius, kPanelRadius);
    };
    const auto label = [&](const QString &text, bool atRight) {
        const double w = std::ceil(metrics.horizontalAdvance(text) + 2 * kLabelPaddingX);
        const QRectF rect(atRight ? span - w : 0.0, 0.0, w, rowHeight);
        panel(rect);
        drawPanelText(painter, rect.adjusted(kLabelPaddingX, kLabelPaddingY, -kLabelPaddingX, -kLabelPaddingY),
                      Qt::AlignCenter, text, ink, m_settings.overlayOutline);
    };
    label(left, false);
    if (!right.isEmpty())
        label(right, true);
    if (legend) {
        const QRectF rect(0.0, rowHeight + kEdgeMargin / 2.0, std::min(legendWidth, span), rowHeight);
        panel(rect);
        double x = rect.left() + kLabelPaddingX;
        const QRectF line(x, rect.top() + kLabelPaddingY, rect.width(), metrics.height());
        drawPanelText(painter, QRectF(x, line.top(), metrics.horizontalAdvance(title) + 1.0, line.height()),
                      Qt::AlignLeft | Qt::AlignVCenter, title, ink, m_settings.overlayOutline);
        x += metrics.horizontalAdvance(title);
        for (int band = 0; band < Comparison::kBands; ++band) {
            x += kEdgeMargin / 2.0;
            const std::array<float, 3> c = Comparison::bandColour(band);
            painter.setPen(QPen(QColor(0, 0, 0, 160), 1.0));
            painter.setBrush(QColor::fromRgbF(c[0], c[1], c[2]));
            painter.drawRect(QRectF(x, line.center().y() - kSwatch / 2.0, kSwatch, kSwatch));
            x += kSwatch + 4.0;
            const QString &caption = captions.at(band);
            drawPanelText(painter, QRectF(x, line.top(), metrics.horizontalAdvance(caption) + 1.0, line.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, caption, ink, m_settings.overlayOutline);
            x += metrics.horizontalAdvance(caption);
        }
    }
    painter.end();
    m_comparisonLabelsSize = image.size();
    m_renderer.setOverlay(Renderer::ComparisonLayer, image);
    requestUpdate();
}

bool ViewerWindow::overDivider(const QPointF &position) const
{
    if (!secondShown() || m_comparison.mode() != Comparison::Mode::Wipe || !m_pointerIn)
        return false;
    const double dpr = devicePixelRatio();
    const double x = std::round(m_comparison.divider() * deviceSize().width()) / dpr;
    const QPointF handle(x, std::round(deviceSize().height() / 2.0) / dpr);
    const QPointF d = position - handle;
    return std::abs(position.x() - x) <= kDividerReach
           || std::hypot(d.x(), d.y()) <= kHandleRadius + kDividerReach;
}

bool ViewerWindow::pressDivider(const QPointF &position)
{
    if (!overDivider(position))
        return false;
    m_dividerDrag = true;
    updateCursor();
    return true;
}

bool ViewerWindow::dragDivider(const QPointF &position)
{
    if (!m_dividerDrag)
        return false;
    const double width = deviceSize().width();
    if (width > 0.0)
        m_comparison.setDivider(position.x() * devicePixelRatio() / width);
    requestUpdate();
    return true;
}

bool ViewerWindow::releaseDivider()
{
    if (!std::exchange(m_dividerDrag, false))
        return false;
    qCInfo(lcComparison) << "divider" << m_comparison.divider();
    updateCursor();
    return true;
}

bool ViewerWindow::secondUnder(const QPointF &position) const
{
    return secondShown() && Comparison::imageAt(comparisonLayout(imageRect()), position * devicePixelRatio()) == 'B';
}

QPointF ViewerWindow::comparisonViewPoint(const QPointF &devicePos) const
{
    // Side by side, a point of B's half stands for the same point of A's: the wheel zooms both about it.
    if (!m_comparison.on() || m_comparison.mode() != Comparison::Mode::SideBySide)
        return devicePos;
    const Comparison::Layout layout = m_comparison.layout(QRectF(), QSizeF(), deviceSize());
    if (!layout.clipB.contains(devicePos))
        return devicePos;
    return devicePos + QPointF(layout.clipA.left() - layout.clipB.left(), 0.0);
}

bool ViewerWindow::pickCompared(const QPointF &position)
{
    // While comparing, a click picks the image shown under it: B, or nothing where neither shows; A
    // through pickAt() as before.
    if (!secondShown())
        return false;
    const Comparison::Layout layout = comparisonLayout(imageRect());
    const char under = Comparison::imageAt(layout, position * devicePixelRatio());
    if (under == 'A')
        return false;
    if (under != 'B')
        return true;
    // B's pixels: the window keeps them while the picker is on, else the cache's copy.
    if (!m_second.pixels) {
        const std::optional<Image> kept = m_cache.find(m_second.path, m_secondLimit);
        if (!kept || !kept->pixels || kept->width != m_second.width || kept->height != m_second.height)
            return true; // left the cache: nothing to read until B is decoded again
        m_second.pixels = kept->pixels;
    }
    Renderer::Frame frame;
    frame.imageRect = layout.b;
    frame.quarterTurns = m_quarterTurns;
    frame.mirrored = m_mirrored;
    const QPointF uv = Renderer::textureCoordinates(frame, position * devicePixelRatio());
    if (!(uv.x() >= 0.0 && uv.y() >= 0.0 && uv.x() < 1.0 && uv.y() < 1.0))
        return true;
    const QPoint texel(std::min(int(uv.x() * m_second.width), m_second.width - 1),
                       std::min(int(uv.y() * m_second.height), m_second.height - 1));
    const std::size_t count = std::size_t(m_second.width) * std::size_t(m_second.height);
    if (m_second.pixels->size() < count * 4)
        return true;
    const qfloat16 *p =
        m_second.pixels->data() + (std::size_t(texel.y()) * std::size_t(m_second.width) + std::size_t(texel.x())) * 4;
    ColorPicker::Sample sample;
    sample.alpha = float(p[3]);
    for (int c = 0; c < 3; ++c)
        sample.rgb[c] = sample.alpha > 0.0f ? float(p[c]) / sample.alpha : 0.0f;
    const double scale = m_second.vector && m_second.documentScale > 0.0 ? 1.0 / m_second.documentScale : 0.0;
    sample.position = ColorPicker::filePixel(texel, QSize(m_second.width, m_second.height),
                                             QSize(m_second.sourceWidth, m_second.sourceHeight), scale);
    // As pickerSource(), for B: its first frame is the one shown (D-140 (2e)).
    ColorPicker::Source source;
    source.colour = m_second.colour;
    source.cmyk = m_second.sourceCmyk;
    source.gray = m_second.sourceGray;
    source.isFloat = m_second.sourceFloat;
    source.bits = m_second.sourceBits;
    source.hasAlpha = m_second.hasAlpha;
    source.hdr = m_second.colour.isHdr() || m_second.maxComponent > 1.0f;
    source.firstFrame = true;
    m_picker.pick(sample, source, QLocale());
    m_pickPath = m_second.path;
    QStringList values;
    for (const ColorPicker::Row &row : m_picker.rows())
        values << row.label + QLatin1Char('=') + row.copy;
    qCInfo(lcComparison).noquote() << "picked B" << QFileInfo(m_second.path).fileName() << values.join(QStringLiteral("; "));
    fillFileValue();
    updateOverlay();
    return true;
}

void ViewerWindow::followPointerImage()
{
    // The information panel describes the image under the pointer (D-140): drawn again when it changes.
    const bool second = m_pointerIn && secondUnder(m_pointer);
    if (second == m_panelSecond)
        return;
    m_panelSecond = second;
    if (m_settings.showInfo)
        updateOverlay();
}
