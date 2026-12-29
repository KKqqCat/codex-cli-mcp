#pragma once
#include "hub.h"
#include <QtWidgets>

class TaskRow;
class Navigation;
class Metric;
class LimitsPage;
class HistoryArchive;
class HistoryPage;
class UsagePage;
class Panel final : public QMainWindow {
    Q_OBJECT
public:
    explicit Panel(Hub &hub);
    ~Panel() override;
    void restore();
    void showPage(const QString &name);
    bool hasTray() const { return tray.isVisible(); }
public slots:
    void updatePanel();
    void showMessage(const QString &text);
    void openSession(Task task);
    void logs(Task task);
    void confirmCancel(Task task);
protected:
    void closeEvent(QCloseEvent *) override;
private:
    Hub &hub;
    QSystemTrayIcon tray;
    QTimer toastTimer;
    QPointer<QDialog> logDialog;
    QMap<QString, Navigation*> views, sources;
    QMap<QString, TaskRow*> rows;
    QString filter, source;
    QLabel *title{}, *liveLabel{}, *toast{}, *footer{}, *instanceCount{};
    QLineEdit *search{};
    QVBoxLayout *sourceList{}, *rowList{};
    QScrollArea *listArea{};
    QStackedWidget *table{};
    QStackedWidget *pages{};
    Navigation *configNav{};
    Navigation *historyNav{}, *usageNav{};
    HistoryArchive *archive{};
    HistoryPage *historyPage{};
    UsagePage *usagePage{};
    LimitsPage *limitsPage{};
    QWidget *side();
    QWidget *body();
    void initTray();
    Metric *workload{}, *rate{}, *online{};
    QLabel *emptyTitle{}, *emptyHint{};
};
