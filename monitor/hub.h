#pragma once
#include <QtCore>
#include <QLocalServer>
#include <QLocalSocket>

bool isLocalPath(const QString &absolutePath);
QString cleanClientName(const QString &name);
QString clientFromImage(const QString &image);
QString parentClient(int pid);
QString clientLabel(const QString &name, int pid = 0);

struct TurnSettings {
    QString model, effort, sandbox, network, approval;
    bool observed = false;
    static TurnSettings fromJson(const QJsonObject &payload);
    QString accessText() const;
    QString networkText() const;
    QString approvalText() const;
    QString description() const;
    bool operator==(const TurnSettings &) const = default;
};

struct TokenUsage {
    qint64 input=-1, cached=-1, output=-1, reasoning=-1, total=-1;
    static TokenUsage fromJson(const QJsonObject &usage);
    TokenUsage withFallback(const TokenUsage &other) const;
    bool complete() const;
    bool operator==(const TokenUsage &) const = default;
};

// Only retain the current turn's counters and the next byte to inspect.
struct TurnCursor {
    qint64 offset = 0;
    QString turnId;
    TokenUsage usage, completed;
    bool skipping = false, stdoutChecked = false, more = false, ambiguous = false;
};

struct Task {
    TurnSettings settings;
    TokenUsage tokens, reported;
    TurnCursor cursor;
    qint64 nextLookup = 0;
    int attempts = 0;
    QString id, instance, title, tool, state, cwd, session, log, error, worktree, clientName;
    int pid = 0, commands = 0, events = 0;
    qint64 started = 0, elapsed = 0;
    bool ephemeral = false, stopping = false, finishing = false;
    bool inheritsHistory() const { return tool=="codex_resume" || tool=="codex_fork"; }
    TokenUsage localTokens() const {
        // On resume, turn.completed.usage can be the entire thread's total.
        // Never display it, even briefly while the per-turn record is loading.
        if (inheritsHistory()) return cursor.ambiguous ? TokenUsage{} : cursor.usage;
        return reported.withFallback(cursor.completed).withFallback(cursor.usage);
    }
    bool canCancel() const;
    QUrl sessionUrl() const;
    QString project() const;
    QString duration() const;
    QString toolName() const;
};

TurnSettings readTurnSettings(const Task &task, const QString &home);
TokenUsage readTurnUsage(const Task &task, const QString &home);

struct Instance {
    QString id, clientName;
    QJsonObject limits;
    int pid = 0, capacity = 0, busy = 0, starts = 0, limit = 0, cooldown = 0;
    QList<Task> tasks;
    QPointer<QLocalSocket> socket;
    QElapsedTimer heartbeat;
};

class Hub final : public QObject {
    Q_OBJECT
public:
    enum Result { Started, Raised, Failed };
    explicit Hub(const QString &directory);
    ~Hub() override;
    Result start(const QString &page = {});
    bool cancel(const Task &task);
    const QMap<QString, Instance> &instances() const { return live; }
    const QString &configDirectory() const { return directory; }
    QList<Task> tasks(const QString &instance = {}) const;
    QString error;
signals:
    void changed();
    void activated(QString page);
    void notification(QString text);
private:
    void acceptClients();
    void receive(QLocalSocket *socket);
    void disconnected(QLocalSocket *socket);
    void consume(QLocalSocket *socket, const QJsonObject &message);
    void loadSettings(Task &task);
    QThreadPool readers;
    QSet<QString> loading;
    QString directory;
    QLockFile lock;
    QLocalServer server;
    QMap<QString, Instance> live;
    QList<Task> recent;
    QHash<QLocalSocket *, QByteArray> buffers;
    QTimer sweep;
    QSet<QString> pending;
};
