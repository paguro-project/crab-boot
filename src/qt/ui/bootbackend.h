// SPDX-License-Identifier: GPL-2.0
#pragma once

#include <QtCore/qelapsedtimer.h>
#include <QtCore/qobject.h>
#include <QtCore/qtimer.h>
#include <QtCore/qvariant.h>

#include "bridge.h"
#include "logmodel.h"

/*
 * The boot as the QML screens see it (Main.qml), in three phases:
 * "boot" while crab-boot's stages run (BootScreen), "menu" (BootMenu),
 * "loading" while the chosen kernel is read, macOS is chosen or the
 * machine powers off (LoadingScreen). Drives the
 * stages and the loading through the host table (bridge.h); both block,
 * so a frame is put on the panel before each and on each progress
 * report.
 */
class BootBackend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)

    /* boot */
    Q_PROPERTY(QString stepTitle READ stepTitle NOTIFY stepChanged)
    Q_PROPERTY(QString stepDetail READ stepDetail NOTIFY stepChanged)
    Q_PROPERTY(int percent READ percent NOTIFY stepChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY stepChanged)

    /* menu */
    Q_PROPERTY(QVariantList entries READ entries NOTIFY entriesChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY entriesChanged)
    Q_PROPERTY(QString hint READ hint NOTIFY entriesChanged)
    /* The last start that failed: why, two lines ("" when none). */
    Q_PROPERTY(QString bootError READ bootError NOTIFY bootErrorChanged)
    Q_PROPERTY(QString bootErrorDetail READ bootErrorDetail NOTIFY bootErrorChanged)
    /* R: the scan runs (it blocks), with what it is doing ("" before the
     * first progress report). */
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanChanged)
    Q_PROPERTY(QString scanDetail READ scanDetail NOTIFY scanChanged)

    /* loading */
    Q_PROPERTY(QString loadTitle READ loadTitle NOTIFY loadChanged)
    Q_PROPERTY(QString loadDetail READ loadDetail NOTIFY loadChanged)
    /* 0..1, or -1 while the size is unknown. */
    Q_PROPERTY(qreal loadProgress READ loadProgress NOTIFY loadChanged)
    Q_PROPERTY(QString loadNotice READ loadNotice NOTIFY loadChanged)
    Q_PROPERTY(QString loadNoticeDetail READ loadNoticeDetail NOTIFY loadChanged)

    /* The boot log (LogView), over any phase. */
    Q_PROPERTY(QObject *log READ log CONSTANT)
    Q_PROPERTY(bool logOpen READ logOpen WRITE setLogOpen NOTIFY logOpenChanged)

public:
    explicit BootBackend(const crabQtHost *host, QObject *parent = nullptr);

    QString phase() const { return mPhase; }
    QString version() const;
    QString qtVersion() const;
    QString stepTitle() const { return mStepTitle; }
    QString stepDetail() const { return mStepDetail; }
    int percent() const { return mPercent; }
    bool failed() const { return mFailed; }
    QVariantList entries() const { return mEntries; }
    QString notice() const { return mNotice; }
    QString hint() const { return mHint; }
    QString bootError() const { return mBootError; }
    QString bootErrorDetail() const { return mBootErrorDetail; }
    bool scanning() const { return mScanning; }
    QString scanDetail() const { return mScanDetail; }
    QString loadTitle() const { return mLoadTitle; }
    QString loadDetail() const { return mLoadDetail; }
    qreal loadProgress() const { return mLoadProgress; }
    QString loadNotice() const { return mLoadNotice; }
    QString loadNoticeDetail() const { return mLoadNoticeDetail; }
    QObject *log() const { return mLog; }
    bool logOpen() const { return mLogOpen; }
    void setLogOpen(bool open);

    /* Runs the stages, then opens the menu (the event loop is up). */
    void start();
    /* From crab-boot (bridge.h: crabQtProgress, crabQtNotice). */
    void progress(crabU32 done, crabU32 total, const QString &detail);
    void notice(bool warn, const QString &l1, const QString &l2);

    Q_INVOKABLE void boot(int index);
    Q_INVOKABLE void rescan();
    /* Powers the machine off; back in the menu with the reason if it
     * cannot. */
    Q_INVOKABLE void powerOff();
    Q_INVOKABLE void toggleLog() { setLogOpen(!mLogOpen); }

signals:
    void phaseChanged();
    void stepChanged();
    void entriesChanged();
    void bootErrorChanged();
    void scanChanged();
    void loadChanged();
    void logOpenChanged();

private:
    void runSteps();
    void openMenu();
    void setPhase(const QString &phase);
    void refresh();
    /* A frame on the panel now (qPaguroPresent), the log brought up to
     * date first when it is open. */
    void present();
    /* The same, or nothing if a frame went out less than a frame ago. */
    void presentSoon();

    const crabQtHost *mHost;
    QString mPhase;
    QString mStepTitle, mStepDetail;
    int mPercent = 0;
    bool mFailed = false;
    QVariantList mEntries;
    QString mNotice, mHint, mBootError, mBootErrorDetail;
    bool mScanning = false;
    QString mScanDetail;
    QString mLoadTitle, mLoadDetail, mLoadNotice, mLoadNoticeDetail;
    qreal mLoadProgress = -1;
    QElapsedTimer mLastFrame;
    LogModel *mLog;
    bool mLogOpen = false;
    QTimer mLogTimer; /* new lines while the menu waits */
};
