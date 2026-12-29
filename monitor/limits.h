#pragma once
#include "hub.h"
#include <QtWidgets>

class LimitsPage final : public QWidget {
    Q_OBJECT
public:
    explicit LimitsPage(Hub &hub);
    bool dirty() const { return draft != saved; }
signals:
    void draftChanged();
protected:
    void showEvent(QShowEvent *) override;
private:
    struct Row {
        QSpinBox *input;
        QPushButton *source, *minus, *plus;
        QLabel *unit;
        int displayed = -1;
    };
    Hub &hub;
    const QString path;
    QMap<QString, Row> rows;
    QJsonObject saved, draft;
    QByteArray original;
    bool blocked = false;
    QLabel *status{}, *subtitle{}, *projection{}, *notice{}, *changes{};
    QPushButton *reload{}, *undo{}, *inherit{}, *apply{};
    QSlider *slider{};
    void load(bool onlyIfChanged = false);
    void save();
    void refresh();
    void warn(const QString &message, bool block);
    void edit(const QString &key, QJsonValue value);
};
