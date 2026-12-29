#pragma once
#include "hub.h"
#include <memory>

// One writer per console. The live task list and its cancellation semantics stay separate.
class HistoryArchive final : public QObject {
    Q_OBJECT
public:
    explicit HistoryArchive(Hub &hub, QObject *parent=nullptr);
    ~HistoryArchive() override;
    void refresh();
    const QList<Task> &tasks() const { return current; }
signals:
    void changed();
    void warning(QString message);
private:
    class Index;
    std::unique_ptr<Index> index;
    Hub &hub;
    QThreadPool worker;
    QTimer timer;
    QList<Task> current;
    QHash<QString,QByteArray> seen;
    bool scanning=false, warned=false;
    void collect(bool scan);
};
