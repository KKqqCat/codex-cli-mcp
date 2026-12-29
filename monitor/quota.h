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
