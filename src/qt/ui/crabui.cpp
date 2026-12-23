// SPDX-License-Identifier: GPL-2.0
/*
 * The QML user interface (bridge.h: crabQtRun): boot screen, menu and
 * kernel loading, over crab-boot's stages and hooks.
 */
#include <QtCore/qcoreapplication.h>
#include <QtCore/qplugin.h>
#include <QtCore/qtimer.h>
#include <QtGui/qfont.h>
#include <QtGui/qguiapplication.h>
#include <QtQml/qqmlapplicationengine.h>
#include <QtQuick/qquickwindow.h>

#include "bootbackend.h"
#include "qpaguro.h"

Q_IMPORT_PLUGIN(QPaguroIntegrationPlugin)

namespace {

/* Long enough for one frame (render, then the copy to the panel). */
constexpr int frameTimeoutMs = 100;
/* Progress reports closer than this share a frame. */
constexpr int frameIntervalMs = 33;
/* Before the first stage, on the boot screen's bar. */
constexpr int startPercent = 10;
/* New log lines while the open log waits for input. */
constexpr int logPollMs = 250;

} // namespace

BootBackend::BootBackend(const crabQtHost *host, QObject *parent)
    : QObject(parent), mHost(host),
      mPhase(host->stepCount ? QStringLiteral("boot") : QStringLiteral("menu")),
      mPercent(startPercent), mLog(new LogModel(host, this)),
      mLogOpen(host->showLog)
{
    if (!host->stepCount)
        refresh();
    mLogTimer.setInterval(logPollMs);
    connect(&mLogTimer, &QTimer::timeout, mLog, &LogModel::sync);
    if (mLogOpen) {
        mLog->sync();
        mLogTimer.start();
    }
}

void BootBackend::setLogOpen(bool open)
{
    if (open == mLogOpen)
        return;
    mLogOpen = open;
    if (open) {
        mLog->sync();
        mLogTimer.start();
    } else {
        mLogTimer.stop();
    }
    emit logOpenChanged();
}

void BootBackend::present()
{
    if (mLogOpen)
        mLog->sync();
    qPaguroPresent(frameTimeoutMs);
    mLastFrame.start();
}

QString BootBackend::version() const
{
    return QString::fromUtf8(mHost->version);
}

QString BootBackend::qtVersion() const
{
    return QString::fromLatin1(qVersion());
}

void BootBackend::setPhase(const QString &phase)
{
    if (phase == mPhase)
        return;
    mPhase = phase;
    emit phaseChanged();
}

void BootBackend::start()
{
    QTimer::singleShot(0, this, [this] {
        if (mPhase == QLatin1String("boot"))
            runSteps();
        else
            openMenu();
    });
}

void BootBackend::runSteps()
{
    qPaguroSetInputEnabled(false);
    for (crabU32 i = 0; i < mHost->stepCount; i++) {
        mStepTitle = QString::fromUtf8(mHost->stepTitle(i));
        mStepDetail.clear();
        emit stepChanged();
        present();

        if (const char *why = mHost->stepRun(i)) {
            mFailed = true;
            mStepTitle = QString::fromUtf8(why);
            mStepDetail.clear();
            emit stepChanged();
            present();
            /* The failure stays on screen; the log can still be opened
             * with whatever input came up. */
            qPaguroShowPointer(mHost->pointer());
            qPaguroSetInputEnabled(true);
            return;
        }
        mPercent = int(mHost->stepPercent(i));
        emit stepChanged();
    }
    present();
    openMenu();
}

void BootBackend::openMenu()
{
    refresh();
    setPhase(QStringLiteral("menu"));
    qPaguroShowPointer(mHost->pointer());
    qPaguroSetInputEnabled(true);
}

void BootBackend::refresh()
{
    mEntries.clear();
    const crabU32 n = mHost->entryCount();
    for (crabU32 i = 0; i < n; i++) {
        crabQtEntry e;
        if (!mHost->entry(i, &e))
            continue;
        mEntries.append(QVariantMap{
            { QStringLiteral("kind"), int(e.kind) },
            { QStringLiteral("title"), QString::fromUtf8(e.title) },
            { QStringLiteral("detail"), QString::fromUtf8(e.detail) },
            { QStringLiteral("picker"), bool(e.flags & crabQtEntryPicker) },
        });
    }
    mNotice = QString::fromUtf8(mHost->notice());
    mHint = QString::fromUtf8(mHost->hint());
    emit entriesChanged();
}

void BootBackend::presentSoon()
{
    if (mLastFrame.isValid() && mLastFrame.elapsed() < frameIntervalMs)
        return;
    present();
}

void BootBackend::progress(crabU32 done, crabU32 total, const QString &detail)
{
    if (mPhase == QLatin1String("boot")) {
        mStepDetail = detail;
        emit stepChanged();
    } else if (mPhase == QLatin1String("loading")) {
        mLoadDetail = detail;
        mLoadProgress = total ? qreal(done) / total : -1;
        emit loadChanged();
    } else if (mScanning) {
        /* Few reports, each followed by a wait (a hub's devices): every
         * one gets its frame, or the wait shows the previous line. */
        mScanDetail = detail;
        emit scanChanged();
        present();
        return;
    } else {
        return;
    }
    presentSoon();
}

void BootBackend::notice(bool warn, const QString &l1, const QString &l2)
{
    Q_UNUSED(warn);
    mLoadNotice = l1;
    mLoadNoticeDetail = l2;
    emit loadChanged();
    present();
}

void BootBackend::boot(int index)
{
    if (mPhase != QLatin1String("menu") || index < 0 || index >= mEntries.size())
        return;
    mLoadTitle = mEntries.at(index).toMap().value(QStringLiteral("title")).toString();
    mLoadDetail.clear();
    mLoadNotice.clear();
    mLoadNoticeDetail.clear();
    mLoadProgress = -1;
    emit loadChanged();
    setPhase(QStringLiteral("loading"));
    qPaguroSetInputEnabled(false);
    qPaguroShowPointer(false);
    present();

    if (mHost->load(crabU32(index))) {
        /* The "Starting" notice is on screen: hand over to crab-boot,
         * which starts the kernel (crabQtRun returns the index). */
        QTimer::singleShot(0, this, [index] { QCoreApplication::exit(index); });
        return;
    }
    mBootError = mLoadNotice;
    mBootErrorDetail = mLoadNoticeDetail;
    emit bootErrorChanged();
    openMenu();
}

void BootBackend::powerOff()
{
    if (mPhase != QLatin1String("menu"))
        return;
    mLoadTitle.clear();
    mLoadDetail.clear();
    mLoadNotice = QStringLiteral("Shutting down");
    mLoadNoticeDetail.clear();
    mLoadProgress = -1;
    emit loadChanged();
    setPhase(QStringLiteral("loading"));
    qPaguroSetInputEnabled(false);
    qPaguroShowPointer(false);
    present();

    /* Returns only when the machine stays on. */
    const char *why = mHost->powerOff();
    mBootError = QStringLiteral("The Mac could not be shut down.");
    mBootErrorDetail = QString::fromUtf8(why ? why : "");
    emit bootErrorChanged();
    openMenu();
}

void BootBackend::rescan()
{
    if (mPhase != QLatin1String("menu") || mScanning)
        return;
    mBootError.clear();
    mBootErrorDetail.clear();
    emit bootErrorChanged();

    /* The scan blocks for seconds (a USB restart, a hub waiting for its
     * devices): say so on the panel first, and take no input meanwhile,
     * so a key pressed during it does not start another. */
    mScanning = true;
    mScanDetail.clear();
    emit scanChanged();
    qPaguroSetInputEnabled(false);
    present();

    mHost->scan();
    refresh();

    mScanning = false;
    mScanDetail.clear();
    emit scanChanged();
    qPaguroSetInputEnabled(true);
}

namespace {

BootBackend *gBackend;

} // namespace

extern "C" void crabQtProgress(crabU32 done, crabU32 total, const char *detail)
{
    if (gBackend)
        gBackend->progress(done, total, QString::fromUtf8(detail));
}

extern "C" void crabQtNotice(bool warn, const char *l1, const char *l2)
{
    if (gBackend)
        gBackend->notice(warn, QString::fromUtf8(l1), QString::fromUtf8(l2));
}

extern "C" crabS32 crabQtRun(const struct crabQtHost *host)
{
    qPaguroSetHost(host);
    qputenv("QT_QPA_PLATFORM", "paguro");
    qputenv("QSG_RENDER_LOOP", "basic");
    /* Auto: 2560x1600 at ~227 ppi is laid out in points, as macOS does;
     * CRAB_UI_SCALE or "crab-scale=<n>" choose another (qpaguro.h). */
    if (const qreal scale = qPaguroUiScale(); scale != 1)
        qputenv("QT_SCALE_FACTOR", QByteArray::number(scale));
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);

    static int argc = 1;
    static char arg0[] = "crab-boot";
    static char *argv[] = { arg0, nullptr };
    /* Never destroyed: crab-boot starts a kernel when this returns. */
    auto *app = new QGuiApplication(argc, argv);
    QGuiApplication::setFont(QFont(QStringLiteral("Fira Sans"), 15));

    gBackend = new BootBackend(host, app);
    auto *engine = new QQmlApplicationEngine(app);
    engine->setInitialProperties({ { QStringLiteral("backend"),
                                     QVariant::fromValue<QObject *>(gBackend) } });
    engine->loadFromModule("Paguro", "Main");
    if (engine->rootObjects().isEmpty()) {
        qWarning("crab-ui: Main.qml did not load");
        gBackend = nullptr;
        return -1;
    }
    gBackend->start();
    return QGuiApplication::exec();
}
