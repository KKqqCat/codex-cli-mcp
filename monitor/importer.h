#pragma once
#include "hub.h"

// One background worker owns this importer. Each batch returns only changed tasks.
class TaskImporter {
public:
    QList<Task> scan(const QString &logRoot, const QString &home, qint64 sinceMs);
    bool pending() const { return more; }
private:
    struct Stamp {
        qint64 marker=0, modified=0, size=0, rolloutSize=0, rolloutModified=0;
        QString rollout;
        bool metadata=false;
        bool operator==(const Stamp &) const = default;
    };
    struct Entry {
        Stamp stamp;
        QString session;
        qint64 started=0;
        bool complete=false;
    };
    QHash<QString,QHash<QString,Entry>> roots;
    bool more=false;
};
