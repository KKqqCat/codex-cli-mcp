#pragma once
#include "hub.h"
#include <QtWidgets>

class Details final : public QDialog {
    Q_OBJECT
public:
    Details(Task task, Hub &hub, QWidget *parent);
    QString id() const { return current.id; }
signals:
    void jump(Task task);
    void cancel(Task task);
private:
    Task current;
    QPlainTextEdit *text{};
    QLabel *stats{}, *source{}, *hint{}, *project{};
    QList<QLabel*> fields, tokenFields;
    QLabel *origin{};
    QPushButton *follow{};
    QPushButton *stop{}, *open{};
    QList<QPushButton *> buttons;
    QTimer update;
    int tab = 0;
    QByteArray previous;
    bool validDirectory() const;
    void refresh();
    void switchTab(int index);
    void updateHeader();
};
