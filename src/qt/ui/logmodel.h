// SPDX-License-Identifier: GPL-2.0
#pragma once

#include <QtCore/qabstractitemmodel.h>
#include <QtCore/qstringlist.h>

#include "bridge.h"

/*
 * crab-boot's boot log (bridge.h: logRead) as a list of lines for
 * LogView.qml. sync() appends what was written since the last call, so
 * the view only creates the new rows.
 */
class LogModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role { TextRole = Qt::UserRole + 1 };

    explicit LogModel(const crabQtHost *host, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /* Reads the new part of the log. */
    void sync();

private:
    const crabQtHost *mHost;
    crabU64 mPos = 0;
    QByteArray mPartial; /* last line, until its newline comes */
    QStringList mLines;
};
