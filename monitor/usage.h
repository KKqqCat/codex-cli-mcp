#pragma once
#include "hub.h"
#include "quotaseries.h"

struct UsageGroup {
    QString name, detail;
    int count=0;
    qint64 total=0;
};

struct UsageStats {
    QDate first;
    int days=0, count=0, known=0, completed=0, failed=0, cancelled=0;
    TokenUsage sums;
    qint64 pairedInput=0, uncached=-1;
    int paired=0, inputCount=0, outputCount=0, reasoningCount=0;
    QList<UsageGroup> periods, projects, models, tools;
};
UsageStats summarize(const QList<Task> &tasks, QDate today, int days, const QString &clientKey={});

class VolumeChart;
class BalanceChart;
class Distribution;
class UsagePage final : public QWidget {
    Q_OBJECT
public:
    explicit UsagePage(const QString &directory);
    ~UsagePage() override;
    void setTasks(const QList<Task> &tasks);
signals:
    void refreshRequested();
protected:
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
private:
    int days=7;
    bool loading=false, more=false, cacheError=false;
    QList<Task> tasks;
    QList<QuotaSnapshot> samples;
    UsageStats stats;
    QuotaSeries reader;
    QThreadPool worker;
    QTimer timer;
    QLabel *subtitle{}, *quotaCaption{}, *tokenCaption{};
    QList<QLabel*> values, notes, breakdown;
    QComboBox *windows{}, *client{};
    QPushButton *models{}, *tools{};
    VolumeChart *bars{};
    BalanceChart *curve{};
    Distribution *projects{}, *share{};
    void scan();
    void renderData();
    void renderQuota();
    void renderShare();
};
