// SPDX-License-Identifier: GPL-2.0
/*
 * QPA platform "paguro": Qt on crab-boot's framebuffer and input devices
 * (docs/QT.md). Built on Qt's framebuffer convenience classes (QFbScreen
 * composes the windows in RAM); the result is copied to the panel in its
 * own pixel format and the pointer is drawn over it, on the panel only. Input comes from crab-boot's
 * input ring, polled while the event loop waits (paguro_poll_idle).
 */
#pragma once

#include <QtCore/qscopedpointer.h>
#include <QtGui/qimage.h>
#include <QtGui/qpa/qplatformcursor.h>
#include <QtGui/qpa/qplatformintegration.h>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <QtFbSupport/private/qfbscreen_p.h>

#include "bridge.h"

QT_BEGIN_NAMESPACE

class QPainter;

/* Set by the front end before QGuiApplication exists. */
void qPaguroSetHost(const crabQtHost *host);
const crabQtHost *qPaguroHost();
/*
 * Scale of the whole UI, device pixels per QML pixel; needs the host.
 * "crab-scale=<n>" in the boot arguments, else the build's CRAB_UI_SCALE,
 * else auto: 2 on the 2560-pixel Retina panel (points, as macOS), else 1.
 * Kept within [1, 4]. The front end turns it into QT_SCALE_FACTOR; the
 * pointer, drawn by the screen, follows it too.
 */
qreal qPaguroUiScale();
/*
 * Runs the event loop until the next frame is on the panel, at most
 * timeoutMs: the front end calls it before handing the CPU to a long
 * crab-boot stage, so what it just changed is seen meanwhile.
 */
void qPaguroPresent(int timeoutMs);
/* Off while crab-boot stages run: the input devices are not up yet, or
 * busy (the drive being read). On by default. */
void qPaguroSetInputEnabled(bool on);
void qPaguroShowPointer(bool on);

class QPaguroScreen;

/* The pointer as QPA sees it; the screen draws it. */
class QPaguroCursor : public QPlatformCursor
{
public:
    explicit QPaguroCursor(QPaguroScreen *screen) : mScreen(screen) { }
    QPoint pos() const override;
    void setPos(const QPoint &pos) override;
#ifndef QT_NO_CURSOR
    void changeCursor(QCursor *, QWindow *) override { }
#endif

private:
    QPaguroScreen *mScreen;
};

class QPaguroScreen : public QFbScreen
{
    Q_OBJECT
public:
    explicit QPaguroScreen(const crabQtHost *host);
    ~QPaguroScreen() override;

    bool initialize() override;
    QDpi logicalBaseDpi() const override { return QDpi(96, 96); }
    QPlatformCursor *cursor() const override { return mPointer.data(); }

    /* Pointer hotspot in device pixels; moving it repaints both places. */
    QPoint pointerPos() const { return mPointerPos; }
    void setPointerPos(const QPoint &pos);
    void setPointerVisible(bool on);
    /* Redraws that reached the panel so far. */
    quint64 frames() const { return mFrames; }

protected:
    QRegion doRedraw() override;

private:
    QRect pointerRect() const;

    const crabQtHost *mHost;
    QImage mPanel;      /* the framebuffer itself */
    QPainter *mBlitter = nullptr;
    QScopedPointer<QPaguroCursor> mPointer;
    QImage mArrow;      /* premultiplied ARGB, panel scale */
    QPoint mArrowHot;
    QPoint mPointerPos;
    bool mPointerOn = false;
    quint64 mFrames = 0;
};

class QPaguroFontDatabase : public QFreeTypeFontDatabase
{
public:
    void populateFontDatabase() override;
    QString fontDir() const override { return QStringLiteral(":/paguro/fonts"); }
};

class QPaguroIntegration : public QPlatformIntegration
{
public:
    QPaguroIntegration();
    ~QPaguroIntegration() override;

    void initialize() override;
    bool hasCapability(Capability cap) const override;

    QPlatformWindow *createPlatformWindow(QWindow *window) const override;
    QPlatformBackingStore *createPlatformBackingStore(QWindow *window) const override;
    QAbstractEventDispatcher *createEventDispatcher() const override;
    QPlatformFontDatabase *fontDatabase() const override;
    QList<QPlatformScreen *> screens() const;

    /* Drains crab-boot's input ring into Qt; true if anything came. */
    bool pollInput();
    QPaguroScreen *screen() const { return mScreen; }

private:
    void keyEvent(const crabQtEvent &e);
    void pointerMoved(int dx, int dy);
    void buttonEvent(const crabQtEvent &e);
    void scrolled(const QPoint &pixels, const QPoint &angle);

    QPaguroScreen *mScreen;
    QScopedPointer<QPaguroFontDatabase> mFontDb;
    Qt::MouseButtons mButtons = Qt::NoButton;
    Qt::KeyboardModifiers mModifiers = Qt::NoModifier;
};

QT_END_NAMESPACE
