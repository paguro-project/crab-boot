// SPDX-License-Identifier: GPL-2.0
#include "qpaguro.h"

#include <QtCore/qcoreapplication.h>
#include <QtCore/qdiriterator.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qfile.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtGui/qscreen.h>
#include <QtGui/qpa/qplatformintegrationplugin.h>
#include <QtGui/qpa/qwindowsysteminterface.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <QtGui/private/qguiapplication_p.h>
#include <QtGui/private/qinputdevicemanager_p.h>
#include <QtGui/private/qinputdevicemanager_p_p.h>
#include <QtFbSupport/private/qfbbackingstore_p.h>
#include <QtFbSupport/private/qfbwindow_p.h>

QT_BEGIN_NAMESPACE

namespace {

const crabQtHost *gHost;
QPaguroIntegration *gIntegration;
bool gInputEnabled = true;

/* InputType in crab-boot's input.h. */
enum : crabU8 {
    inputKey = 1,
    inputFinger = 2,
    inputMotion = 3,
    inputButton = 4,
    inputPointer = 5,
    inputWheel = 6,
};

/* keymap.h special codes. */
enum : crabU8 {
    keyBackspace = 0x08,
    keyTab = 0x09,
    keyEnter = 0x0a,
    keyEsc = 0x1b,
    keyLeft = 0x81,
    keyRight = 0x82,
    keyDown = 0x83,
    keyUp = 0x84,
};

/* HID keyboard usages (USB HID Usage Tables, page 0x07). */
int modifierKey(crabU16 usage, Qt::KeyboardModifier *mod)
{
    switch (usage) {
    case 0xe0: case 0xe4: *mod = Qt::ControlModifier; return Qt::Key_Control;
    case 0xe1: case 0xe5: *mod = Qt::ShiftModifier; return Qt::Key_Shift;
    case 0xe2: case 0xe6: *mod = Qt::AltModifier; return Qt::Key_Alt;
    case 0xe3: case 0xe7: *mod = Qt::MetaModifier; return Qt::Key_Meta;
    default: return 0;
    }
}

int functionKey(crabU16 usage)
{
    if (usage >= 0x3a && usage <= 0x45) /* F1..F12 */
        return Qt::Key_F1 + (usage - 0x3a);
    switch (usage) {
    case 0x49: return Qt::Key_Insert;
    case 0x4a: return Qt::Key_Home;
    case 0x4b: return Qt::Key_PageUp;
    case 0x4c: return Qt::Key_Delete;
    case 0x4d: return Qt::Key_End;
    case 0x4e: return Qt::Key_PageDown;
    default: return 0;
    }
}

} // namespace

void qPaguroSetHost(const crabQtHost *host)
{
    gHost = host;
}

const crabQtHost *qPaguroHost()
{
    return gHost;
}

/* CRAB_UI_SCALE (CMakeLists.txt): "auto" or a factor. */
#ifndef crabUiScale
#define crabUiScale "auto"
#endif

namespace {

constexpr qreal uiScaleMin = 1.0;
constexpr qreal uiScaleMax = 4.0;

/* A factor within [uiScaleMin, uiScaleMax], or 0 for "auto" or junk. */
qreal parseUiScale(const QByteArray &text, const char *from)
{
    if (text.isEmpty() || text == "auto")
        return 0;
    bool ok = false;
    const double f = text.toDouble(&ok);
    if (!ok || f < uiScaleMin || f > uiScaleMax) {
        qWarning("crab-ui: %s: scale \"%s\" ignored (auto, or %g to %g)", from,
                 text.constData(), uiScaleMin, uiScaleMax);
        return 0;
    }
    return f;
}

/* The value of "crab-scale=" in the boot arguments, empty if absent. */
QByteArray cmdlineScale(const char *cmdline)
{
    if (!cmdline)
        return {};
    const QByteArray line(cmdline, qstrnlen(cmdline, crabQtCmdlineMax));
    const QByteArray key("crab-scale=");
    QByteArray found;
    for (const QByteArray &word : line.split(' ')) /* the last one wins */
        if (word.startsWith(key))
            found = word.mid(key.size());
    return found;
}

} // namespace

qreal qPaguroUiScale()
{
    static qreal scale = 0;
    if (scale)
        return scale;
    scale = parseUiScale(cmdlineScale(gHost ? gHost->cmdline : nullptr),
                         "crab-scale");
    if (!scale)
        scale = parseUiScale(crabUiScale, "CRAB_UI_SCALE");
    if (!scale)
        scale = gHost && gHost->fbWidth >= 2560 ? 2 : 1;
    return scale;
}

/* ---- pointer ------------------------------------------------------ */

namespace {

/* Arrow in the macOS style: black fill, white outline, soft shadow.
 * Outline in points, hotspot at the tip (0, 0). */
QImage makeArrow(qreal scale, QPoint *hot)
{
    QPainterPath arrow;
    arrow.moveTo(0, 0);
    arrow.lineTo(0, 17);
    arrow.lineTo(4, 13.2);
    arrow.lineTo(6.6, 19.2);
    arrow.lineTo(9.4, 18);
    arrow.lineTo(6.9, 12.2);
    arrow.lineTo(12.2, 12.2);
    arrow.closeSubpath();

    const qreal margin = 3;
    const QSizeF size(12.2 + 2 * margin + 1, 19.2 + 2 * margin + 2);
    QImage img((size * scale).toSize(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    p.translate(margin, margin);
    /* Shadow: a few widening translucent strokes below the arrow. */
    for (int i = 3; i >= 1; i--) {
        p.setPen(QPen(QColor(0, 0, 0, 22), 1.5 + i, Qt::SolidLine, Qt::RoundCap,
                      Qt::RoundJoin));
        p.setBrush(QColor(0, 0, 0, 22));
        p.drawPath(arrow.translated(0, 1));
    }
    p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::black);
    p.drawPath(arrow);
    p.end();

    *hot = (QPointF(margin, margin) * scale).toPoint();
    return img;
}

} // namespace

QPoint QPaguroCursor::pos() const
{
    return mScreen->pointerPos();
}

void QPaguroCursor::setPos(const QPoint &pos)
{
    mScreen->setPointerPos(pos);
}

/* ---- screen ------------------------------------------------------- */

QPaguroScreen::QPaguroScreen(const crabQtHost *host)
    : mHost(host), mPointer(new QPaguroCursor(this))
{
}

QPaguroScreen::~QPaguroScreen()
{
    delete mBlitter;
}

bool QPaguroScreen::initialize()
{
    const int w = int(mHost->fbWidth), h = int(mHost->fbHeight);
    mGeometry = QRect(0, 0, w, h);
    mDepth = 32;
    mFormat = QImage::Format_RGB32;
    /* MacBook Air (M1, 2020): 13.3" 2560x1600, about 227 pixels per inch
     * (Apple's technical specifications). */
    mPhysicalSize = QSizeF(w * 25.4 / 227.0, h * 25.4 / 227.0);

    /* x2r10g10b10 (depth 30) or x8r8g8b8, see fb.h. */
    const QImage::Format panel =
        mHost->fbBpp == 30 ? QImage::Format_RGB30 : QImage::Format_RGB32;
    mPanel = QImage(reinterpret_cast<uchar *>(uintptr_t(mHost->fbBase)), w, h,
                    qsizetype(mHost->fbStride), panel);

    QFbScreen::initializeCompositor();
    /* The UI's scale (QT_SCALE_FACTOR, crabui.cpp); x1.2: the size of
     * the macOS default arrow. */
    mArrow = makeArrow(qPaguroUiScale() * 1.2, &mArrowHot);
    mPointerPos = mGeometry.center();
    return true;
}

QRect QPaguroScreen::pointerRect() const
{
    return QRect(mPointerPos - mArrowHot, mArrow.size());
}

void QPaguroScreen::setPointerPos(const QPoint &pos)
{
    if (pos == mPointerPos)
        return;
    if (mPointerOn)
        setDirty(pointerRect());
    mPointerPos = pos;
    if (mPointerOn)
        setDirty(pointerRect());
}

void QPaguroScreen::setPointerVisible(bool on)
{
    if (on == mPointerOn)
        return;
    mPointerOn = on;
    setDirty(pointerRect());
}

/* The pointer never enters mScreenImage: it is drawn on the panel after
 * the copy, over the freshly copied pixels below it. */
QRegion QPaguroScreen::doRedraw()
{
    QRegion touched = QFbScreen::doRedraw();
    if (touched.isEmpty())
        return touched;
    if (!mBlitter)
        mBlitter = new QPainter(&mPanel);
    mBlitter->setCompositionMode(QPainter::CompositionMode_Source);
    for (const QRect &r : touched)
        mBlitter->drawImage(r, mScreenImage, r);

    mFrames++;
    const QRect pr = pointerRect().intersected(mGeometry);
    if (mPointerOn && touched.intersects(pr)) {
        /* Parts of pr outside touched still hold the last arrow. */
        mBlitter->drawImage(pr, mScreenImage, pr);
        mBlitter->setCompositionMode(QPainter::CompositionMode_SourceOver);
        mBlitter->drawImage(pointerRect().topLeft(), mArrow);
        touched += pr;
    }
    return touched;
}

/* ---- fonts -------------------------------------------------------- */

/* The fonts are resources (src/qt/ui/CMakeLists.txt), :/paguro/fonts. */
void QPaguroFontDatabase::populateFontDatabase()
{
    QDirIterator it(fontDir(), { QStringLiteral("*.ttf"), QStringLiteral("*.otf") },
                    QDir::Files);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        addTTFile(f.readAll(), QFile::encodeName(path));
    }
}

/* ---- integration -------------------------------------------------- */

void qPaguroPresent(int timeoutMs)
{
    if (!gIntegration)
        return;
    const QPaguroScreen *s = gIntegration->screen();
    const quint64 start = s->frames();
    QElapsedTimer t;
    t.start();
    /* The window renders on an update timer, then the screen copies the
     * result to the panel on a posted event: run both. */
    while (s->frames() == start && t.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents);
}

void qPaguroSetInputEnabled(bool on)
{
    gInputEnabled = on;
}

void qPaguroShowPointer(bool on)
{
    if (gIntegration)
        gIntegration->screen()->setPointerVisible(on);
}

QPaguroIntegration::QPaguroIntegration()
    : mScreen(new QPaguroScreen(gHost)), mFontDb(new QPaguroFontDatabase)
{
    gIntegration = this;
}

QPaguroIntegration::~QPaguroIntegration()
{
    gIntegration = nullptr;
    QWindowSystemInterface::handleScreenRemoved(mScreen);
}

void QPaguroIntegration::initialize()
{
    if (mScreen->initialize())
        QWindowSystemInterface::handleScreenAdded(mScreen);

    /* Tell Qt what is connected. */
    auto *idm = QInputDeviceManagerPrivate::get(QGuiApplicationPrivate::inputDeviceManager());
    idm->setDeviceCount(QInputDeviceManager::DeviceTypeKeyboard, 1);
}

bool QPaguroIntegration::hasCapability(Capability cap) const
{
    switch (cap) {
    case ThreadedPixmaps:
    case ThreadedOpenGL:
    case OpenGL:
    case RhiBasedRendering:
    case WindowManagement:
        return false;
    default:
        return QPlatformIntegration::hasCapability(cap);
    }
}

QPlatformWindow *QPaguroIntegration::createPlatformWindow(QWindow *window) const
{
    return new QFbWindow(window);
}

QPlatformBackingStore *QPaguroIntegration::createPlatformBackingStore(QWindow *window) const
{
    return new QFbBackingStore(window);
}

QAbstractEventDispatcher *QPaguroIntegration::createEventDispatcher() const
{
    return createUnixEventDispatcher();
}

QPlatformFontDatabase *QPaguroIntegration::fontDatabase() const
{
    return mFontDb.data();
}

QList<QPlatformScreen *> QPaguroIntegration::screens() const
{
    return { mScreen };
}

void QPaguroIntegration::keyEvent(const crabQtEvent &e)
{
    const QEvent::Type type = e.state ? QEvent::KeyPress : QEvent::KeyRelease;
    Qt::KeyboardModifier mod = Qt::NoModifier;
    int key = modifierKey(e.info, &mod);
    if (key) {
        mModifiers.setFlag(mod, e.state != 0);
        QWindowSystemInterface::handleKeyEvent(nullptr, type, key, mModifiers);
        return;
    }

    QString text;
    switch (e.code) {
    case keyEnter: key = Qt::Key_Return; text = QStringLiteral("\r"); break;
    case keyTab: key = Qt::Key_Tab; text = QStringLiteral("\t"); break;
    case keyEsc: key = Qt::Key_Escape; break;
    case keyBackspace: key = Qt::Key_Backspace; break;
    case keyLeft: key = Qt::Key_Left; break;
    case keyRight: key = Qt::Key_Right; break;
    case keyDown: key = Qt::Key_Down; break;
    case keyUp: key = Qt::Key_Up; break;
    default:
        if (e.code >= 0x20 && e.code < 0x7f) {
            const char c = char(e.code);
            /* Qt::Key values are the upper-case ASCII codes. */
            key = (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
            if (!(mModifiers & (Qt::ControlModifier | Qt::MetaModifier)))
                text = QString(QLatin1Char(c));
        } else {
            key = functionKey(e.info);
        }
    }
    if (key)
        QWindowSystemInterface::handleKeyEvent(nullptr, type, key, mModifiers, text);
}

void QPaguroIntegration::pointerMoved(int dx, int dy)
{
    const QRect g = mScreen->geometry();
    const QPoint p = mScreen->pointerPos();
    mScreen->setPointerPos(QPoint(qBound(g.left(), p.x() + dx, g.right()),
                                  qBound(g.top(), p.y() + dy, g.bottom())));
    const QPointF pos = mScreen->pointerPos();
    QWindow *w = mScreen->topLevelAt(pos.toPoint());
    const QPointF local = w ? pos - w->handle()->geometry().topLeft() : pos;
    QWindowSystemInterface::handleMouseEvent(w, local, pos, mButtons, Qt::NoButton,
                                             QEvent::MouseMove, mModifiers);
}

void QPaguroIntegration::buttonEvent(const crabQtEvent &e)
{
    const Qt::MouseButton b = e.code == 2 ? Qt::RightButton
                            : e.code == 3 ? Qt::MiddleButton
                                          : Qt::LeftButton;
    mButtons.setFlag(b, e.state != 0);
    const QPointF pos = mScreen->pointerPos();
    QWindow *w = mScreen->topLevelAt(pos.toPoint());
    const QPointF local = w ? pos - w->handle()->geometry().topLeft() : pos;
    QWindowSystemInterface::handleMouseEvent(w, local, pos, mButtons, b,
                                             e.state ? QEvent::MouseButtonPress
                                                     : QEvent::MouseButtonRelease,
                                             mModifiers);
}

void QPaguroIntegration::scrolled(const QPoint &pixels, const QPoint &angle)
{
    const QPointF pos = mScreen->pointerPos();
    QWindow *w = mScreen->topLevelAt(pos.toPoint());
    const QPointF local = w ? pos - w->handle()->geometry().topLeft() : pos;
    QWindowSystemInterface::handleWheelEvent(w, local, pos, pixels, angle, mModifiers);
}

bool QPaguroIntegration::pollInput()
{
    if (!gHost)
        return false;
    gHost->pump();
    bool any = false;
    crabQtEvent e;
    while (gHost->pop(&e)) {
        any = true;
        switch (e.type) {
        case inputKey:
            keyEvent(e);
            break;
        case inputButton:
            buttonEvent(e);
            break;
        case inputWheel:
            /* USB mouse: notches, + away from the user. */
            scrolled(QPoint(), QPoint(0, e.dy * 120));
            break;
        case inputMotion:
            if (e.code >= 2) {
                /* Two fingers: scrolling, content follows the fingers. */
                scrolled(QPoint(e.dx, e.dy), QPoint(e.dx, e.dy) * 2);
                break;
            }
            [[fallthrough]];
        case inputPointer:
        case inputFinger: {
            crabS32 dx = 0, dy = 0;
            if (gHost->pointerDelta(&e, &dx, &dy))
                pointerMoved(dx, dy);
            break;
        }
        default:
            break;
        }
    }
    return any;
}

/* ---- plugin ------------------------------------------------------- */

class QPaguroIntegrationPlugin : public QPlatformIntegrationPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "paguro.json")
public:
    QPlatformIntegration *create(const QString &system, const QStringList &) override
    {
        if (system.compare(QLatin1StringView("paguro"), Qt::CaseInsensitive) == 0 && gHost)
            return new QPaguroIntegration;
        return nullptr;
    }
};

QT_END_NAMESPACE

/* libpaguro-posix calls this while poll() waits (qt/posix/files.c). */
extern "C" int paguro_poll_idle(void)
{
    return gIntegration && gInputEnabled && gIntegration->pollInput();
}

/*
 * The RHI scene graph's shaders are left out of the Qt build
 * (qt/patches/qtdeclarative/0002-*); Qt Quick still registers them at
 * start-up (Q_INIT_RESOURCE in qsgdefaultcontext.cpp). The software
 * adaptation never loads them.
 */
int qInitResources_scenegraph_shaders()
{
    return 1;
}

#include "qpaguro.moc"
