#include "appearance.h"
#include "decoders.h"
#include "formats.h"
#include "image.h"
#include "openwith.h"
#include "settings.h"
#include "viewer.h"

#include <QApplication>
#include <QByteArrayView>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QLibraryInfo>
#include <QPainter>
#include <QScopeGuard>
#include <QScreen>
#include <QSplashScreen>
#include <QTimer>
#include <QtPlugin>

#include <cstring>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <utility>

#if defined(Q_OS_WIN)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#ifdef IMAGEVIEWER_VULKAN
#include <QVersionNumber>
#include <QVulkanInstance>
#include <rhi/qrhi.h>
#endif

// The reader of the PNG, JPEG, GIF and WebP images inside the files Qt reads for us, in place of
// Qt's own (qtimage.cpp, D-68, D-71).
Q_IMPORT_PLUGIN(OiioImagePlugin)

namespace {

constexpr int kWelcomeSide = 512; // the welcome screen's logo, logical pixels (the owner, D-113)
constexpr int kWelcomeMs = 2000;   // ...and how long it shows

// macOS delivers files opened from Finder as QFileOpenEvent, not argv. Until the window is shown
// (after the welcome screen's 2 s, D-113) the file waits, and then wins over the last image that
// would be reopened: Finder's file arrives as soon as the event loop runs.
class FileOpenFilter : public QObject {
public:
    explicit FileOpenFilter(ViewerWindow *window) : m_window(window) {}

    // The window is shown: from now on a file opens at once. The file that waited, if any.
    QString takeWaiting()
    {
        m_shown = true;
        return std::exchange(m_waiting, QString());
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::FileOpen) {
            const QString file = static_cast<QFileOpenEvent *>(event)->file();
            if (m_shown)
                m_window->openFile(file);
            else
                m_waiting = file;
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    ViewerWindow *m_window;
    QString m_waiting;
    bool m_shown = false;
};

// `imageviewer --info <file>`: decode headlessly and report what the colour
// pipeline sees. Used by CI smoke tests and for diagnosing files.
// With `thumbnail` > 0, the file decoded as the gallery does at that side (tests, diagnosis).
int printInfo(const QString &path, int thumbnail)
{
    QTextStream out(stdout);
    const Image image = thumbnail > 0 ? decodeThumbnailImage(path, thumbnail, 0) : decodeImage(path, 0);
    if (!image.isValid()) {
        out << "error: " << image.error << Qt::endl;
        return 1;
    }
    out << "file:        " << path << '\n'
        << "codec:       " << image.codec << '\n'
        << "size:        " << image.width << 'x' << image.height << '\n'
        << "source:      " << image.sourceChannels << " ch, " << image.sourceBits << " bits"
        << (image.sourceFloat ? " float" : "") << (image.hasAlpha ? ", alpha" : "") << '\n'
        << "orientation: " << image.orientation << '\n'
        << "colour:      " << image.colour.description << (image.colour.isHdr() ? " [HDR]" : "") << '\n'
        << "max:         " << image.maxComponent << "x SDR white ("
        << image.maxComponent * color::kSdrReferenceWhiteNits << " nits)\n"
        << "decode:      " << QString::number(image.decodeMs, 'f', 1) << " ms\n";
    if (const CameraInfo &c = image.camera; !c.isEmpty()) {
        QStringList parts;
        for (const QString &text : {c.make, c.model, c.lens})
            if (!text.isEmpty())
                parts << text;
        if (c.exposureTime > 0)
            parts << exposureTimeText(c.exposureTime, QLocale::c()) + QStringLiteral(" s");
        if (c.fNumber > 0)
            parts << QStringLiteral("f/") + QString::number(c.fNumber, 'f', 1);
        if (c.iso > 0)
            parts << QStringLiteral("ISO %1").arg(c.iso);
        if (c.focalLength > 0)
            parts << QString::number(c.focalLength, 'f', 0) + QStringLiteral(" mm");
        if (c.taken.isValid())
            parts << c.taken.toString(Qt::ISODate);
        out << "camera:      " << parts.join(QStringLiteral(" | ")) << '\n';
    }
    if (const std::shared_ptr<Animation> &animation = image.animation) {
        // Every frame once, as the viewer plays them (at most 10 000).
        QStringList durations;
        Animation::Frame frame;
        QString error;
        int frames = 0;
        for (int i = 1; i <= 10000; ++i) {
            if (!animation->frame(i, &frame, &error)) {
                out << "error: frame " << i << ": " << error << Qt::endl;
                return 1;
            }
            if (frame.index == 0)
                break;
            frames = i;
        }
        QStringList firstPixels; // straight colour of pixel (0,0) of each frame
        for (int i = 0; i <= frames && i < 8; ++i) {
            animation->frame(i, &frame, &error);
            durations << QString::number(frame.durationMs);
            const qfloat16 *p = frame.pixels->data();
            const float a = p[3];
            QStringList rgb;
            for (int c = 0; c < 3; ++c)
                rgb << QString::number(a > 0 ? float(p[c]) / a : 0.0f, 'f', 3);
            firstPixels << rgb.join(QLatin1Char(' '));
        }
        const QString more = frames >= 8 ? QStringLiteral(" ...") : QString();
        out << "frames:      " << frames + 1 << ", loops " << animation->loopCount() << ", ms "
            << durations.join(QLatin1Char(' ')) << more << '\n'
            << "frame px:    " << firstPixels.join(QStringLiteral(" | ")) << more << '\n';
    }
    // First pixel in working units, useful for colour checks on synthetic files.
    const qfloat16 *pixel = image.pixels->data();
    const float a = pixel[3];
    out << "pixel[0,0]:  " << (a > 0 ? float(pixel[0]) / a : 0.f) << ' ' << (a > 0 ? float(pixel[1]) / a : 0.f) << ' '
        << (a > 0 ? float(pixel[2]) / a : 0.f) << " a=" << a << Qt::endl;
    return 0;
}

struct RenderOptions {
    QString output = QStringLiteral("sdr"); // sdr | edr | scrgb | pq
    float white = 0.0f;                     // nits; 0 = default for the output
    float peak = 0.0f;                      // nits (scrgb, pq) or headroom (edr); 0 = default
    float exposureEv = 0.0f;
    bool toneMap = true;
    float tolerance = 1e-3f; // largest accepted GPU-vs-reference error
    QString pfm;             // optional dump of the GPU result
#ifdef IMAGEVIEWER_COMPARISON
    QString compare;         // A/B comparison (D-140): B's file; empty: the image alone
    QString compareMode;     // wipe | toggle | side | difference
    bool compareSwap = false;
#endif
};

// Little-endian float RGB, rows bottom to top (Portable Float Map).
bool writePfm(const QString &path, const std::vector<float> &rgba, int width, int height)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QStringLiteral("PF\n%1 %2\n-1.0\n").arg(width).arg(height).toLatin1());
    std::vector<float> row(std::size_t(width) * 3);
    for (int y = height - 1; y >= 0; --y) {
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 3; ++c)
                row[std::size_t(x) * 3 + c] = rgba[(std::size_t(y) * width + x) * 4 + c];
        file.write(reinterpret_cast<const char *>(row.data()), qint64(row.size() * sizeof(float)));
    }
    return true;
}

// The output the harness renders for (--output, --white, --peak).
bool harnessOutput(const RenderOptions &opt, Renderer::Output *output)
{
    if (opt.output == QLatin1String("sdr"))
        *output = Renderer::sdrOutput();
    else if (opt.output == QLatin1String("edr"))
        *output = Renderer::edrOutput(opt.peak > 0 ? opt.peak : 4.0f);
    else if (opt.output == QLatin1String("scrgb"))
        *output = Renderer::scRgbOutput(opt.white > 0 ? opt.white : 80.0f, opt.peak > 0 ? opt.peak : 1000.0f);
    else if (opt.output == QLatin1String("pq"))
        *output = Renderer::pqOutput(opt.white > 0 ? opt.white : color::kSdrReferenceWhiteNits,
                                     opt.peak > 0 ? opt.peak : 1000.0f);
    else
        return false;
    return true;
}

// `imageviewer --panel-check`: the legibility of the information panels (D-49). Draws the
// panels' default style over a uniform image, at SDR white and at the output's peak, through
// the real shader and blending, reads the target back and measures, as luminance relative to
// SDR white, the panel's background and its label, value and outline pixels.
int panelCheck(const RenderOptions &opt, QVulkanInstance *vulkan)
{
    QTextStream out(stdout);
    Renderer::Output output;
    if (!harnessOutput(opt, &output)) {
        out << "error: unknown output " << opt.output << Qt::endl;
        return 2;
    }
    Renderer renderer(nullptr);
    renderer.setVulkanInstance(vulkan);
    QString error;
    if (!renderer.initialize(&error)) {
        out << "error: " << error << Qt::endl;
        return 4;
    }

    // 16-pixel cells: the background alone, then a label, a value and an outline pixel on it, a
    // glyph edge (a value half covering the background) and a value at half opacity on nothing.
    constexpr int cell = 16, cells = 6;
    const QSize size(cell * cells, cell);
    const Settings style; // the defaults
    QImage overlay(size, QImage::Format_RGBA8888_Premultiplied);
    overlay.fill(Qt::transparent);
    {
        QPainter painter(&overlay);
        painter.fillRect(QRect(0, 0, 5 * cell, cell), style.panelBackground());
        painter.fillRect(QRect(cell, 0, cell, cell), style.panelText(Settings::kPanelLabelGrey));
        painter.fillRect(QRect(2 * cell, 0, cell, cell), style.panelText(Settings::kPanelValueGrey));
        painter.fillRect(QRect(3 * cell, 0, cell, cell), QColor(0, 0, 0, style.panelText(0).alpha()));
        painter.setOpacity(0.5);
        painter.fillRect(QRect(4 * cell, 0, 2 * cell, cell), style.panelText(Settings::kPanelValueGrey));
    }
    renderer.setOverlay(Renderer::InfoLayer, overlay);

    Renderer::Frame frame;
    frame.imageRect = QRectF(QPointF(0, 0), QSizeF(size));
    frame.nearest = true;
    frame.overlayRects[Renderer::InfoLayer] = QRectF(QPointF(0, 0), QSizeF(size));
    const color::OutputStage stage = Renderer::stageFor(output, frame);
    const auto relativeLuminance = [&](const float *rgba) {
        if (output.mode == Renderer::OutputMode::Sdr)
            return double(color::luminance(color::srgbToLinear(rgba[0]), color::srgbToLinear(rgba[1]),
                                           color::srgbToLinear(rgba[2])));
        if (output.mode == Renderer::OutputMode::Pq) // BT.2020 primaries, nits
            return (0.2627 * color::pqToNits(rgba[0]) + 0.6780 * color::pqToNits(rgba[1])
                    + 0.0593 * color::pqToNits(rgba[2])) / stage.scale;
        return double(color::luminance(rgba[0], rgba[1], rgba[2])) / stage.scale;
    };
    // What SDR shows (D-49): the premultiplied sRGB-encoded UI pixel over the encoded content,
    // with the sRGB curve extended above SDR white; relative luminance, 1 = SDR white.
    const auto sdrLike = [&](int c, float level) {
        const uchar *texel = overlay.constScanLine(cell / 2) + std::size_t(c * cell + cell / 2) * 4;
        const float under = color::linearToSrgb(level), keep = 1.0f - texel[3] / 255.0f;
        float rgb[3];
        for (int i = 0; i < 3; ++i)
            rgb[i] = color::srgbToLinear(texel[i] / 255.0f + under * keep);
        return double(color::luminance(rgb[0], rgb[1], rgb[2]));
    };
    const auto contrast = [](double a, double b) { return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05); };

    out << "output:    " << output.description << '\n';
    int failures = 0;
    // Over SDR white the labels must read against the panel itself (WCAG AA, 4.5:1); over the
    // brightest content the output can show, against their outline (off by default, D-58: over HDR
    // highlights the labels then need it; its option is dormant, D-139). Every cell must come out
    // as SDR would show it.
    for (const float level : {1.0f, stage.peak / stage.scale}) {
        auto pixels = std::make_shared<std::vector<qfloat16>>(std::size_t(size.width()) * size.height() * 4);
        for (std::size_t i = 0; i < pixels->size(); i += 4) {
            (*pixels)[i] = (*pixels)[i + 1] = (*pixels)[i + 2] = qfloat16(level);
            (*pixels)[i + 3] = qfloat16(1.0f);
        }
        renderer.setImage(pixels, size);
        frame.contentPeak = frame.contentLuminancePeak = level;
        std::vector<float> rgba;
        if (!renderer.renderToBuffer(frame, output, size, &rgba, &error)) {
            out << "error: " << error << Qt::endl;
            return 4;
        }
        double y[cells];
        for (int c = 0; c < cells; ++c)
            y[c] = relativeLuminance(&rgba[(std::size_t(cell / 2) * size.width() + c * cell + cell / 2) * 4]);
        const double labelContrast = contrast(y[1], level <= 1.0f ? y[0] : y[3]);
        out << "under " << level << ": background " << y[0] << ", label " << y[1] << ", value " << y[2]
            << ", outline " << y[3] << ", glyph edge " << y[4] << ", half-opaque text " << y[5]
            << ", label contrast " << labelContrast << " against the " << (level <= 1.0f ? "background" : "outline")
            << '\n';
        if (!(labelContrast >= 4.5)) {
            out << "FAIL: label contrast below 4.5:1" << '\n';
            ++failures;
        }
        for (int c = 0; c < cells; ++c) {
            const double expected = sdrLike(c, level);
            if (!(std::abs(y[c] - expected) <= 0.005 * std::max(1.0, expected))) {
                out << "FAIL: cell " << c << " under " << level << ": " << y[c] << ", " << expected << " as in SDR" << '\n';
                ++failures;
            }
        }
        if (level >= stage.peak / stage.scale)
            break; // an SDR output: its peak is SDR white
    }
    out.flush();
    return failures == 0 ? 0 : 3;
}

// `imageviewer --render <file>`: the fidelity harness (docs/PLAN.md §10). Draws the
// image 1:1 offscreen through the real shader for a chosen output, reads the target
// back and compares every pixel with color::applyOutputStage().
int renderHarness(const QString &path, const RenderOptions &opt, QVulkanInstance *vulkan)
{
    QTextStream out(stdout);
    Image image = decodeImage(path, 0);
    if (!image.isValid()) {
        out << "error: " << image.error << Qt::endl;
        return 1;
    }

    Renderer::Output output;
    if (!harnessOutput(opt, &output)) {
        out << "error: unknown output " << opt.output << Qt::endl;
        return 2;
    }

    Renderer::Frame frame;
    frame.imageRect = QRectF(0, 0, image.width, image.height);
    frame.nearest = true;
    frame.background[0] = frame.background[1] = frame.background[2] = 0.0f; // translucency over black
    frame.exposure = std::exp2(opt.exposureEv);
    frame.toneMap = opt.toneMap;
    frame.contentPeak = image.maxComponent;
    frame.contentLuminancePeak = image.maxLuminance;
    frame.absoluteLuminance = image.colour.isAbsolute();
    const color::OutputStage stage = Renderer::stageFor(output, frame);

    Renderer renderer(nullptr);
    renderer.setVulkanInstance(vulkan);
    QString error;
    if (!renderer.initialize(&error)) {
        out << "error: " << error << Qt::endl;
        return 4;
    }
    const std::vector<qfloat16> &source = *image.pixels; // shared with the renderer, never modified
    const QSize size(image.width, image.height);
    renderer.setImage(image.pixels, size);
    std::vector<float> gpu;
    if (!renderer.renderToBuffer(frame, output, size, &gpu, &error)) {
        out << "error: " << error << Qt::endl;
        return 4;
    }

    double worst = 0.0;
    std::size_t worstAt = 0;
    float expected[4];
    for (std::size_t i = 0; i < gpu.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            expected[c] = float(source[i + c]);
        color::applyOutputStage(stage, expected);
        for (int c = 0; c < 4; ++c) {
            // A NaN or infinity on either side is the worst possible error, never a silent pass.
            const double e = std::isfinite(gpu[i + c]) && std::isfinite(expected[c])
                                 ? std::abs(double(gpu[i + c]) - expected[c]) / std::max(1.0, std::abs(double(expected[c])))
                                 : std::numeric_limits<double>::infinity();
            if (!(e <= worst)) {
                worst = e;
                worstAt = i + c;
            }
        }
    }

    const double toNits = output.nitsPerUnit;
    out << "file:      " << path << '\n'
        << "backend:   " << renderer.backendName() << " (" << renderer.deviceName() << ")\n"
        << "output:    " << output.description << '\n'
        << "stage:     scale " << stage.scale << ", peak " << stage.peak << " (" << stage.peak * toNits
        << " nits), exposure " << stage.exposure << '\n';
    if (stage.sourcePeak > stage.peak)
        out << "tone map:  BT.2390 " << stage.sourcePeak * toNits << " -> " << stage.peak * toNits << " nits, knee "
            << color::eetfKneeNits(float(stage.sourcePeak * toNits), float(stage.peak * toNits)) << " nits\n";
    else
        out << "tone map:  none (clip at " << stage.peak * toNits << " nits)\n";
    const std::size_t px = worstAt / 4;
    out << "max error: " << worst << " at (" << px % std::size_t(size.width()) << ',' << px / std::size_t(size.width())
        << ") channel " << worstAt % 4 << '\n'
        << "pixel[0,0]: " << gpu[0] << ' ' << gpu[1] << ' ' << gpu[2] << " a=" << gpu[3] << Qt::endl;

    if (!opt.pfm.isEmpty() && !writePfm(opt.pfm, gpu, size.width(), size.height())) {
        out << "error: cannot write " << opt.pfm << Qt::endl;
        return 5;
    }
    if (worst > opt.tolerance) {
        out << "FAIL: GPU output differs from the reference by more than " << opt.tolerance << Qt::endl;
        return 3;
    }
    return 0;
}

#ifdef IMAGEVIEWER_COMPARISON
// `imageviewer --render <A> --compare <B> --compare-mode <mode>`: the A/B comparison's harness (D-140). A
// and B of one size drawn 1:1 offscreen in a mode (side by side: a target twice as wide), without the
// divider, and every pixel compared with the CPU's: A's or B's output stage, each at its own scale with the
// EETF shared, or ΔE_ITP's band colour (Comparison) drawn as the interface's colours. Where ΔE_ITP lies
// within 1 % of a band's edge, either band's colour passes: the GPU computes in single precision, and PQ's
// exponent (78.84) turns its pow()'s error into up to about 0.5 % of a small ΔE_ITP.
int compareHarness(const QString &pathA, const RenderOptions &opt, QVulkanInstance *vulkan)
{
    QTextStream out(stdout);
    const Image a = decodeImage(pathA, 0), b = decodeImage(opt.compare, 0);
    for (const Image *image : {&a, &b})
        if (!image->isValid()) {
            out << "error: " << image->error << Qt::endl;
            return 1;
        }
    if (a.width != b.width || a.height != b.height) {
        out << "error: A and B must be of one size" << Qt::endl;
        return 2;
    }
    Renderer::Output output;
    if (!harnessOutput(opt, &output)) {
        out << "error: unknown output " << opt.output << Qt::endl;
        return 2;
    }
    Comparison comparison;
    comparison.setOn(true);
    const QString mode = opt.compareMode.toLower();
    if (mode == QLatin1String("wipe") || mode.isEmpty())
        comparison.setMode(Comparison::Mode::Wipe);
    else if (mode == QLatin1String("toggle"))
        comparison.setMode(Comparison::Mode::Toggle);
    else if (mode == QLatin1String("side"))
        comparison.setMode(Comparison::Mode::SideBySide);
    else if (mode == QLatin1String("difference"))
        comparison.setMode(Comparison::Mode::Difference);
    else {
        out << "error: unknown comparison mode " << opt.compareMode << Qt::endl;
        return 2;
    }
    if (opt.compareSwap)
        comparison.swap();
    const QSize imageSize(a.width, a.height);
    const bool side = comparison.mode() == Comparison::Mode::SideBySide;
    const QSize size(side ? 2 * a.width : a.width, a.height);
    const QRectF aRect(comparison.viewOrigin(QSizeF(size)), QSizeF(imageSize));
    const Comparison::Layout layout = comparison.layout(aRect, QSizeF(imageSize), QSizeF(size));

    Renderer::Frame frame;
    frame.imageRect = layout.a;
    frame.nearest = true;
    frame.background[0] = frame.background[1] = frame.background[2] = 0.0f;
    frame.exposure = std::exp2(opt.exposureEv);
    frame.toneMap = opt.toneMap;
    frame.contentPeak = a.maxComponent;
    frame.contentLuminancePeak = a.maxLuminance;
    frame.absoluteLuminance = a.colour.isAbsolute();
    frame.second = true;
    frame.secondRect = layout.b;
    frame.firstClip = layout.clipA;
    frame.secondClip = layout.clipB;
    frame.difference = layout.difference;
    frame.secondNearest = true;
    frame.secondContentPeak = b.maxComponent;
    frame.secondContentLuminancePeak = b.maxLuminance;
    frame.secondAbsoluteLuminance = b.colour.isAbsolute();
    const color::OutputStage stageA = Renderer::stageFor(output, frame), stageB = Renderer::stageFor(output, frame, true);

    Renderer renderer(nullptr);
    renderer.setVulkanInstance(vulkan);
    QString error;
    if (!renderer.initialize(&error)) {
        out << "error: " << error << Qt::endl;
        return 4;
    }
    renderer.setImage(a.pixels, imageSize);
    renderer.setSecondImage(b.pixels, imageSize);
    std::vector<float> gpu;
    if (!renderer.renderToBuffer(frame, output, size, &gpu, &error)) {
        out << "error: " << error << Qt::endl;
        return 4;
    }

    double worst = 0.0;
    std::size_t worstAt = 0, edges = 0, shownA = 0, shownB = 0, differing = 0;
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x) {
            const QPointF p(x + 0.5, y + 0.5);
            const std::size_t at = (std::size_t(y) * std::size_t(size.width()) + std::size_t(x)) * 4;
            std::vector<std::array<float, 4>> accepted;
            if (layout.difference) {
                const std::size_t t = (std::size_t(y) * std::size_t(a.width) + std::size_t(x)) * 4;
                float ca[3], cb[3];
                for (int c = 0; c < 3; ++c) {
                    ca[c] = float((*a.pixels)[t + c]);
                    cb[c] = float((*b.pixels)[t + c]);
                }
                const bool same = ca[0] == cb[0] && ca[1] == cb[1] && ca[2] == cb[2];
                const double deltaE = same ? 0.0 : Comparison::deltaEItp(ca, cb);
                differing += same ? 0 : 1;
                QList<int> bands = {same ? 0 : std::max(1, Comparison::band(deltaE))};
                for (const double edge : Comparison::kBandEdges)
                    if (!same && std::abs(deltaE - edge) <= 1e-2 * edge) {
                        bands = {Comparison::band(edge * (1.0 - 2e-2)), Comparison::band(edge * (1.0 + 2e-2))};
                        ++edges;
                    }
                for (const int band : bands) {
                    const std::array<float, 3> colour = Comparison::bandColour(band);
                    std::array<float, 4> e = {0.0f, 0.0f, 0.0f, 1.0f};
                    for (int c = 0; c < 3; ++c)
                        e[c] = color::srgbToLinear(colour[c]) * float(stageA.scale); // the interface's colours
                    color::encodeOutput(stageA.encoding, e.data());
                    accepted.push_back(e);
                }
            } else {
                const char which = Comparison::imageAt(layout, p);
                const Image &image = which == 'B' ? b : a;
                const QRectF &rect = which == 'B' ? layout.b : layout.a;
                (which == 'B' ? shownB : shownA) += 1;
                const std::size_t t = (std::size_t(y) * std::size_t(a.width) + std::size_t(x - int(rect.left()))) * 4;
                std::array<float, 4> e;
                for (int c = 0; c < 4; ++c)
                    e[c] = float((*image.pixels)[t + c]);
                color::applyOutputStage(which == 'B' ? stageB : stageA, e.data());
                accepted.push_back(e);
            }
            double best = std::numeric_limits<double>::infinity();
            for (const std::array<float, 4> &e : accepted) {
                double pixelWorst = 0.0;
                for (int c = 0; c < 3; ++c) {
                    const double d = std::isfinite(gpu[at + c]) && std::isfinite(e[c])
                                         ? std::abs(double(gpu[at + c]) - e[c]) / std::max(1.0, std::abs(double(e[c])))
                                         : std::numeric_limits<double>::infinity();
                    pixelWorst = std::max(pixelWorst, d);
                }
                best = std::min(best, pixelWorst);
            }
            if (!(best <= worst)) {
                worst = best;
                worstAt = at;
            }
        }
    }
    const std::size_t px = worstAt / 4;
    out << "file:      " << pathA << " | " << opt.compare << '\n'
        << "backend:   " << renderer.backendName() << " (" << renderer.deviceName() << ")\n"
        << "output:    " << output.description << '\n'
        << "mode:      " << mode << (opt.compareSwap ? " (swapped)" : "") << ", A " << shownA << " px, B " << shownB
        << " px, differing " << differing << " px, at a band's edge " << edges << '\n'
        << "stages:    A scale " << stageA.scale << ", B scale " << stageB.scale << ", peak " << stageA.peak
        << ", source peak " << stageA.sourcePeak << '\n'
        << "max error: " << worst << " at (" << px % std::size_t(size.width()) << ',' << px / std::size_t(size.width())
        << ")" << Qt::endl;
    if (!opt.pfm.isEmpty() && !writePfm(opt.pfm, gpu, size.width(), size.height())) {
        out << "error: cannot write " << opt.pfm << Qt::endl;
        return 5;
    }
    if (worst > opt.tolerance) {
        out << "FAIL: GPU output differs from the reference by more than " << opt.tolerance << Qt::endl;
        return 3;
    }
    return 0;
}
#endif

// Qt's plugins from this Qt's own plugin directory and the application's only, never from a
// directory in QT_PLUGIN_PATH (D-68): Qt asks a plugin library before OiioImagePlugin, a static
// one [code: qtbase v6.12.0 qfactoryloader.cpp, metaData()], so one of Qt's other image plugins
// there would decode what icon and cursor files embed. Called once the application exists:
// the platform's plugins, loaded with it, are not affected.
void ignorePluginPathVariable()
{
    const QStringList variable = qEnvironmentVariable("QT_PLUGIN_PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    if (variable.isEmpty())
        return;
    QStringList own; // the same directory may be in the variable too (aqtinstall's environment)
    for (const QString &dir : {QLibraryInfo::path(QLibraryInfo::PluginsPath), QCoreApplication::applicationDirPath()})
        own << QDir(dir).canonicalPath();
    QStringList added;
    for (const QString &dir : variable)
        if (const QString canonical = QDir(dir).canonicalPath(); !canonical.isEmpty() && !own.contains(canonical))
            added << canonical;
    QStringList paths = QCoreApplication::libraryPaths();
    paths.removeIf([&added](const QString &path) { return added.contains(QDir(path).canonicalPath()); });
    QCoreApplication::setLibraryPaths(paths);
}

// Modes that never open a window run on a QCoreApplication: no platform plugin is
// loaded, so they work headless (CI checks the packaged binaries this way).
bool isConsoleMode(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        const QByteArrayView arg(argv[i]);
        if (arg == "--") // everything after it is a file name
            return false;
        if (arg == "--info" || arg == "--formats" || arg == "--open-with" || arg == "-h" || arg == "--help" || arg == "--help-all" || arg == "-v"
            || arg == "--version")
            return true;
#if defined(Q_OS_WIN)
        if (arg == "-?") // QCommandLineParser's help option on Windows
            return true;
#endif
    }
    return false;
}

#if defined(Q_OS_WIN)
// ImageViewer.exe is a GUI-subsystem program: from a terminal its output would vanish.
// Console modes attach to the parent console when stdout is not already redirected.
void attachParentConsole()
{
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((out == nullptr || out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE *stream = nullptr;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        freopen_s(&stream, "CONOUT$", "w", stderr);
    }
}
#endif

// Parses an optional numeric option; a malformed value is an error, not a silent 0.
bool readNumber(const QCommandLineParser &parser, const QCommandLineOption &option, float *out)
{
    if (!parser.isSet(option))
        return true;
    bool ok = false;
    const float v = parser.value(option).toFloat(&ok);
    if (!ok || !std::isfinite(v)) {
        QTextStream(stderr) << "error: invalid number for --" << option.names().constFirst() << ": "
                            << parser.value(option) << Qt::endl;
        return false;
    }
    *out = v;
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    // The decode worker (D-38): no Qt application, no settings, nothing but the decode.
    if (argc >= 2 && std::strcmp(argv[1], "--decode-worker") == 0)
        return runDecodeWorker(argc, argv);
    const bool console = isConsoleMode(argc, argv);
#if defined(Q_OS_WIN)
    if (console)
        attachParentConsole();
#endif
    if (!console)
        ViewerWindow::prepareMenuBar(); // before the application object makes the menus (D-136)
    const std::unique_ptr<QCoreApplication> app = console ? std::make_unique<QCoreApplication>(argc, argv)
                                                          : std::make_unique<QApplication>(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("ImageViewer"));
    QCoreApplication::setOrganizationName(QStringLiteral("Cristallumnis"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("cristallumnis.com"));
    QCoreApplication::setApplicationVersion(QStringLiteral(IMAGEVIEWER_VERSION));
    ignorePluginPathVariable();
#ifndef Q_OS_MACOS
    // Not on macOS: Qt makes the application's icon the Dock's (NSApp.applicationIconImage), which
    // would replace the bundle's .icns, on Apple's grid, with the full-bleed PNG while it runs (D-78).
    if (!console)
        QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/imageviewer.png"))); // D-66
#endif
    // Runs after the viewer window (declared later, destroyed first) has waited for its last
    // decode, and before the application object goes.
    const auto decoders = qScopeGuard(&shutdownDecoders);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Image viewer with verifiable SDR/HDR colour fidelity."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption infoOption(QStringLiteral("info"),
                                        QStringLiteral("Decode the file, print what the colour pipeline sees, exit."));
    parser.addOption(infoOption);
    const QCommandLineOption thumbnailOption(QStringLiteral("thumbnail"),
                                             QStringLiteral("--info: decode as the gallery's thumbnail of this side does."),
                                             QStringLiteral("pixels"));
    parser.addOption(thumbnailOption);
    const QCommandLineOption formatsOption(QStringLiteral("formats"),
                                           QStringLiteral("Print the file formats each decoder of this build reads, exit."));
    parser.addOption(formatsOption);
    const QCommandLineOption openWithOption(
        QStringLiteral("open-with"),
        QStringLiteral("Print the applications the system offers for the file (default first) and, on Linux, "
                       "the command each would run, exit."));
    parser.addOption(openWithOption);
    const QCommandLineOption renderOption(
        QStringLiteral("render"),
        QStringLiteral("Fidelity harness: render the file offscreen 1:1, compare with the CPU reference, exit."));
    const QCommandLineOption outputOption(QStringLiteral("output"), QStringLiteral("--render output: sdr, edr, scrgb or pq."),
                                          QStringLiteral("mode"), QStringLiteral("sdr"));
    const QCommandLineOption whiteOption(QStringLiteral("white"), QStringLiteral("--render SDR white in nits (scrgb, pq)."),
                                         QStringLiteral("nits"));
    const QCommandLineOption peakOption(QStringLiteral("peak"),
                                        QStringLiteral("--render display peak in nits (scrgb, pq) or headroom (edr)."),
                                        QStringLiteral("value"));
    const QCommandLineOption exposureOption(QStringLiteral("exposure"), QStringLiteral("--render exposure in stops."),
                                            QStringLiteral("ev"));
    const QCommandLineOption noToneMapOption(QStringLiteral("no-tonemap"),
                                             QStringLiteral("--render: clip instead of BT.2390 tone mapping."));
    const QCommandLineOption toleranceOption(QStringLiteral("tolerance"),
                                             QStringLiteral("--render largest accepted error (default 0.001)."),
                                             QStringLiteral("value"));
    const QCommandLineOption pfmOption(QStringLiteral("pfm"), QStringLiteral("--render: write the GPU result as PFM."),
                                       QStringLiteral("file"));
    const QCommandLineOption panelCheckOption(
        QStringLiteral("panel-check"),
        QStringLiteral("Measure the information panels' contrast offscreen for --output, --white, --peak; exit."));
    parser.addOptions({renderOption, outputOption, whiteOption, peakOption, exposureOption, noToneMapOption,
                       toleranceOption, pfmOption, panelCheckOption});
#ifdef IMAGEVIEWER_COMPARISON
    // A/B comparison (D-140): its harness.
    const QCommandLineOption compareOption(QStringLiteral("compare"), QStringLiteral("--render: B, compared with the file."),
                                           QStringLiteral("file"));
    const QCommandLineOption compareModeOption(QStringLiteral("compare-mode"),
                                               QStringLiteral("--compare mode: wipe, toggle, side or difference."),
                                               QStringLiteral("mode"));
    const QCommandLineOption compareSwapOption(QStringLiteral("compare-swap"), QStringLiteral("--compare: A and B swapped."));
    parser.addOptions({compareOption, compareModeOption, compareSwapOption});
#endif
    parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Image or folder to open."));
    parser.process(*app);
    const QStringList files = parser.positionalArguments();
    if (parser.isSet(formatsOption)) {
        QTextStream out(stdout);
        for (const QString &line : formatReport())
            out << line << '\n';
        return 0;
    }

    if (parser.isSet(openWithOption)) {
        if (files.isEmpty()) {
            QTextStream(stderr) << "error: --open-with needs a file\n";
            return 2;
        }
        QTextStream out(stdout);
        const QString file = QFileInfo(files.first()).absoluteFilePath();
        for (const OpenWithApp &app : openWithApps(file))
            out << app.name << '\t' << app.id << '\t' << openWithCommand(app, file).join(QLatin1Char('|')) << '\n';
        return 0;
    }

    const bool harness = parser.isSet(renderOption);
    const bool panels = parser.isSet(panelCheckOption);
    if ((parser.isSet(infoOption) || harness) && files.isEmpty()) {
        QTextStream(stderr) << "error: --info and --render need a file\n\n" << parser.helpText();
        return 2;
    }
    if (parser.isSet(infoOption)) {
        int thumbnail = 0;
        if (parser.isSet(thumbnailOption)) {
            bool ok = false;
            thumbnail = parser.value(thumbnailOption).toInt(&ok);
            if (!ok || thumbnail <= 0 || thumbnail > 16384) {
                QTextStream(stderr) << "error: invalid number for --thumbnail: " << parser.value(thumbnailOption) << Qt::endl;
                return 2;
            }
        }
        return printInfo(files.first(), thumbnail);
    }

    QVulkanInstance *vulkan = nullptr;
#ifdef IMAGEVIEWER_VULKAN
    QVulkanInstance instance;
    instance.setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
    instance.setApiVersion(QVersionNumber(1, 1));
    if (qEnvironmentVariable("IMAGEVIEWER_RHI") != QLatin1String("opengl") && instance.create())
        vulkan = &instance;
#endif

    if (harness || panels) {
        RenderOptions opt;
        opt.output = parser.value(outputOption).toLower();
        if (!readNumber(parser, whiteOption, &opt.white) || !readNumber(parser, peakOption, &opt.peak)
            || !readNumber(parser, exposureOption, &opt.exposureEv) || !readNumber(parser, toleranceOption, &opt.tolerance))
            return 2;
        opt.toneMap = !parser.isSet(noToneMapOption);
        opt.pfm = parser.value(pfmOption);
#ifdef IMAGEVIEWER_COMPARISON
        opt.compare = parser.value(compareOption); // A/B comparison (D-140)
        opt.compareMode = parser.value(compareModeOption);
        opt.compareSwap = parser.isSet(compareSwapOption);
        if (!panels && !opt.compare.isEmpty())
            return compareHarness(files.first(), opt, vulkan);
#endif
        return panels ? panelCheck(opt, vulkan) : renderHarness(files.first(), opt, vulkan);
    }

    // The interface only: --info and --render output stays English (tests parse it).
    const Settings settings = Settings::load();
    applyLanguage(settings.language);
    applyAppearance(settings.fontSize); // before the first widget (D-86)

    ViewerWindow window(vulkan);
    FileOpenFilter fileOpenFilter(&window);
    app->installEventFilter(&fileOpenFilter);
    const SessionState session = SessionState::load();
    const auto start = [&window, &fileOpenFilter, &session, &files, &settings] {
        window.showRestored(session);
        if (const QString opened = fileOpenFilter.takeWaiting(); !opened.isEmpty())
            window.openFile(opened);
        else if (!files.isEmpty())
            window.openFile(files.first());
        else if (settings.reopenLastImage && !session.lastFile.isEmpty() && QFileInfo::exists(session.lastFile))
            window.openFile(session.lastFile);
    };
    // The welcome screen (the owner, D-113): the application's logo, 512 logical pixels, in the
    // middle of the screen the window opens on, for 2 s before it; off by default.
    std::unique_ptr<QSplashScreen> welcome;
    if (settings.welcomeScreen) {
        QScreen *screen = QGuiApplication::primaryScreen();
        if (settings.rememberGeometry && session.geometry.isValid())
            if (QScreen *at = QGuiApplication::screenAt(session.geometry.center()))
                screen = at;
        const qreal dpr = screen ? screen->devicePixelRatio() : 1.0;
        QPixmap logo(QStringLiteral(":/imageviewer.png"));
        logo = logo.scaled(QSize(kWelcomeSide, kWelcomeSide) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        logo.setDevicePixelRatio(dpr);
        welcome = std::make_unique<QSplashScreen>(screen, logo, Qt::WindowStaysOnTopHint);
        welcome->setAttribute(Qt::WA_TranslucentBackground); // the logo's own shape, where the system composes windows
        welcome->show();
    }
    if (welcome)
        QTimer::singleShot(kWelcomeMs, &window, [&welcome, start] {
            welcome->close();
            welcome.reset();
            start();
        });
    else
        start();
    // For the tests (D-94): a tick every 20 ms, and a message when the event loop answers one more
    // than 100 ms late, that is, when the interface did not respond; render() names its own long
    // frames. Only with the category on.
    QTimer heartbeat;
    QElapsedTimer sinceTick;
    if (lcLatency().isDebugEnabled()) {
        QObject::connect(&heartbeat, &QTimer::timeout, [&sinceTick] {
            if (const qint64 late = sinceTick.restart() - 20; late > 100)
                qCDebug(lcLatency) << "the event loop answered" << late << "ms late";
        });
        sinceTick.start();
        heartbeat.start(20);
    }
    return app->exec();
}
