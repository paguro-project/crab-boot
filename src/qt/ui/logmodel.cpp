// SPDX-License-Identifier: GPL-2.0
#include "logmodel.h"

namespace {

/* Older lines are dropped from the view past this. */
constexpr int maxLines = 20000;

} // namespace

LogModel::LogModel(const crabQtHost *host, QObject *parent)
    : QAbstractListModel(parent), mHost(host)
{
}

int LogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mLines.size());
}

QVariant LogModel::data(const QModelIndex &index, int role) const
{
    if (role != TextRole || !index.isValid() || index.row() >= mLines.size())
        return {};
    return mLines.at(index.row());
}

QHash<int, QByteArray> LogModel::roleNames() const
{
    return { { TextRole, "line" } };
}

void LogModel::sync()
{
    QByteArray text = mPartial;
    char buf[4096];
    for (;;) {
        const crabU32 n = mHost->logRead(&mPos, buf, sizeof(buf));
        if (!n)
            break;
        text.append(buf, n);
    }
    const qsizetype end = text.lastIndexOf('\n');
    if (end < 0) {
        mPartial = text;
        return;
    }
    mPartial = text.mid(end + 1);

    QStringList fresh;
    for (const QByteArray &line : text.left(end).split('\n')) {
        QByteArray l = line;
        if (l.endsWith('\r'))
            l.chop(1);
        fresh.append(QString::fromUtf8(l));
    }
    const int drop = qMax(0, int(mLines.size() + fresh.size()) - maxLines);
    if (drop) {
        const int old = qMin(drop, int(mLines.size()));
        if (old) {
            beginRemoveRows(QModelIndex(), 0, old - 1);
            mLines.remove(0, old);
            endRemoveRows();
        }
        fresh.remove(0, drop - old);
    }
    if (fresh.isEmpty())
        return;
    beginInsertRows(QModelIndex(), int(mLines.size()), int(mLines.size() + fresh.size() - 1));
    mLines.append(fresh);
    endInsertRows();
}
