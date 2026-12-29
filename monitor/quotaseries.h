#pragma once
#include "quota.h"

// Use on one worker. A call returns the available history immediately after a
// bounded pass, most recent files first. Call again if pending() is true.
class QuotaSeries {
public:
    void setCacheDirectory(const QString &directory);
    QList<QuotaSnapshot> scan(const QString &home, qint64 sinceMs);
    bool pending() const { return more; }
    bool cacheError() const { return error; }
private:
    // Processed bytes form the interval [low,high). New appends advance high;
    // historical backfill moves low towards the start of the same file.
    struct Cursor {
        qint64 birth=0, modified=0, low=0, high=0;
    };
    QString directory, homeId;
    QHash<QString,Cursor> cursors;
    QMap<qint64,QuotaSnapshot> samples;
    QElapsedTimer lastSave;
    bool more=false, error=false, dirty=false;
    void insert(QuotaSnapshot sample);
    void load(qint64 cutoff);
    void save();
    bool read(const QString &path,qint64 low,qint64 high,qint64 cutoff);
};
