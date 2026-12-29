#pragma once
#include <QtCore>
#include <QtWidgets>

struct QuotaWindow {
    int minutes = 0;
    double used = 0;
    qint64 reset = 0; // Unix seconds, zero if absent
    QString label() const;
    bool expired(qint64 now) const { return reset && reset<=now; }
    QString remaining(qint64 now) const;
    QString countdown(qint64 now) const;
};
struct QuotaSnapshot {
    QString plan;
    qint64 time = 0; // Event time in milliseconds. Never the log file's mtime.
    QList<QuotaWindow> windows;
    QString planLabel() const;
};

// Shared by the live header and historical chart. Never follow junctions or
// links into another tree while looking for the local Codex recordings.
namespace QuotaData {
QuotaSnapshot parseSnapshot(const QByteArray &line);
bool localDirectory(const QString &path);
bool regularFile(const QString &path,bool allowMissing=false);
QList<QFileInfo> rollouts(const QString &home,int limit,qint64 modifiedSince=0);
}

// Only numeric windows, timestamps and the plan identifier survive a scan.
class LocalQuota {
public:
    QuotaSnapshot scan(const QString &home);
private:
    struct Entry {
        qint64 modified = -1, size = -1;
        QuotaSnapshot latest;
    };
    QHash<QString,Entry> recent;
};

class QuotaBar final : public QWidget {
public:
    QuotaBar();
    ~QuotaBar() override;
protected:
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
private:
    struct Meter {
        QWidget *area;
        QLabel *name, *value, *reset;
        QProgressBar *progress;
    };
    QLabel *plan, *stamp, *empty;
    QList<Meter> meters;
    LocalQuota reader;
    QThreadPool worker;
    QTimer timer;
    bool pending=false;
    void refresh();
    void display(const QuotaSnapshot &snapshot);
};
