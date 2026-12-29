#pragma once
#include "hub.h"
#include <QtWidgets>

class HistoryPage final : public QWidget {
    Q_OBJECT
public:
    explicit HistoryPage(QWidget *parent=nullptr);
    void setTasks(const QList<Task> &tasks);
    void focusSearch();
signals:
    void logs(Task task);
    void openSession(Task task);
protected:
    void showEvent(QShowEvent *event) override;
private:
    struct Row;
    QList<Task> tasks;
    QList<int> matches;
    QList<Row*> rows;
    QLineEdit *search;
    QComboBox *status, *client;
    QAbstractButton *allDates;
    QPushButton *reset, *prev, *next;
    QLabel *count, *footer, *pageNumber, *emptyTitle, *emptyHint;
    QScrollArea *scroll;
    QStackedWidget *body;
    QDate today;
    int days=0, page=0;
    void filter(bool resetPage=true);
    void display(bool scrollToTop);
};
