#include "hub.h"
#include <windows.h>
#include <algorithm>

// A persisted path must not redirect local readers to a share, link or junction.
bool isLocalPath(const QString &absolutePath) {
    const QString path=QDir::fromNativeSeparators(absolutePath);
    if (path.size()<3 || !path.front().isLetter() || path.mid(1,2)!=":/" ||
        path.indexOf(':',2)>=0 || path.contains(QChar::Null)) return false;
    auto native=QDir::toNativeSeparators(path.left(3));
    const auto drive=GetDriveTypeW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK) return false;
    const auto parts=path.mid(3).split('/',Qt::SkipEmptyParts);
    for (const auto &part:parts) {
        if (part.endsWith('.') || part.endsWith(' ')) return false;
        native+=part;
        const auto attrs=GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
        if (attrs==INVALID_FILE_ATTRIBUTES) {
            const auto err=GetLastError();
            if (err!=ERROR_FILE_NOT_FOUND && err!=ERROR_PATH_NOT_FOUND) return false;
        } else if (attrs & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE)) return false;
        native+='\\';
    }
    return true;
}

static bool validId(const QString &id) {
    static const QRegularExpression uuid("^[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}$",
                                         QRegularExpression::CaseInsensitiveOption);
    return uuid.match(id).hasMatch();
}

bool Task::canCancel() const { return state == "running" && !stopping && !finishing; }
QUrl Task::sessionUrl() const {
    if (ephemeral || !validId(session)) return {};
    return QUrl("codex://threads/" + session);
}
QString Task::project() const {
    if (cwd.isEmpty()) return "未记录项目";
    const QString name = QDir(cwd).dirName();
    return name.isEmpty() ? cwd : name;
}
QString Task::duration() const {
    if (elapsed<0) return "—";
    if (elapsed<1000 && state!="running") return "< 1 秒";
    const auto seconds = qMax<qint64>(elapsed, 0) / 1000;
    return QString("%1:%2:%3").arg(seconds/3600, 2, 10, QChar('0'))
        .arg(seconds/60%60, 2, 10, QChar('0')).arg(seconds%60, 2, 10, QChar('0'));
}
QString Task::toolName() const {
    if (tool == "codex_resume") return "续接";
    if (tool == "codex_fork") return "分叉";
    if (tool == "codex_review") return "审查";
    return tool=="codex_exec" ? "执行" : "未记录";
}

Hub::Hub(const QString &dir) : directory(dir), lock(dir + "/monitor.lock") {
    readers.setMaxThreadCount(2);
    connect(&server, &QLocalServer::newConnection, this, &Hub::acceptClients);
    connect(&sweep, &QTimer::timeout, this, [this] {
        for (auto *socket : buffers.keys()) {
            const auto id = socket->property("instance").toString();
            if (id.isEmpty() || (live.contains(id) && live[id].heartbeat.elapsed() > 18000))
                socket->abort();
        }
    });
}

Hub::~Hub() {
    readers.clear();
    readers.waitForDone();
    sweep.stop();
    if (server.isListening()) {
        QFile::remove(directory + "/monitor.pipe");
        server.close();
    }
    for (auto *socket : buffers.keys()) {
        socket->disconnect(this);
        socket->abort();
    }
}

Hub::Result Hub::start(const QString &page) {
    if (!QDir().mkpath(directory)) {
        error = "无法创建本地通信目录\n" + directory;
        return Failed;
    }
    const QString file = directory + "/monitor.pipe";
    if (!lock.tryLock(250)) {
        QFile in(file);
        if (in.open(QIODevice::ReadOnly)) {
            const auto name = QString::fromLatin1(in.read(128));
            if (QRegularExpression("^codex-cli-mcp-[0-9a-f]{32}$").match(name).hasMatch()) {
                QLocalSocket other;
                other.connectToServer(name);
                if (other.waitForConnected(1200)) {
                    const QJsonObject request{{"type","activate"},{"page",page},{"settings",page=="settings"}};
                    other.write(QJsonDocument(request).toJson(QJsonDocument::Compact)+'\n');
                    other.flush();
                    if (other.bytesToWrite()) other.waitForBytesWritten(800);
                    other.disconnectFromServer();
                    return Raised;
                }
            }
        }
        error = "控制台已启动或通信目录不可用。请查看系统托盘。";
        return Failed;
    }
    server.setSocketOptions(QLocalServer::UserAccessOption);
    const QString name = "codex-cli-mcp-" + QUuid::createUuid().toString(QUuid::Id128);
    if (!server.listen(name)) {
        error = server.errorString();
        return Failed;
    }
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(name.toLatin1()) != name.size() || !out.commit()) {
        error = "无法发布本地管道地址\n" + file;
        return Failed;
    }
    sweep.start(10000);
    return Started;
}

void Hub::acceptClients() {
    while (auto *socket = server.nextPendingConnection()) {
        socket->setParent(this);
        socket->setReadBufferSize(2 * 1024 * 1024);
        buffers.insert(socket, {});
        connect(socket, &QLocalSocket::readyRead, this, [=,this] { receive(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [=,this] { disconnected(socket); });
        if (socket->bytesAvailable()) receive(socket);
    }
}

void Hub::receive(QLocalSocket *socket) {
    if (!buffers.contains(socket)) return;
    buffers[socket].append(socket->readAll());
    while (buffers.contains(socket)) {
        auto &buf = buffers[socket];
        qsizetype n = buf.indexOf('\n');
        if (n < 0) {
            if (buf.size() >= 2 * 1024 * 1024) socket->abort();
            return;
        }
        auto data = QJsonDocument::fromJson(buf.left(n));
        buf.remove(0, n + 1);
        if (!data.isObject()) { socket->abort(); return; }
        consume(socket, data.object());
    }
}

void Hub::consume(QLocalSocket *socket, const QJsonObject &msg) {
    const auto type = msg["type"].toString();
    if (type == "activate") {
        emit activated(msg["settings"].toBool() ? QString("settings") : msg["page"].toString());
        return;
    }
    const auto id = msg["instance"].toString();
    if (!validId(id)) return;
    const auto existing = socket->property("instance").toString();
    if ((!existing.isEmpty() && existing != id) || (live.contains(id) && live[id].socket != socket)) return;
    if (type == "cancelled" && existing == id) {
        if (pending.remove(msg["task_id"].toString()))
            emit notification(msg["status"].toString() == "cancelled" ? "已取消任务" : "任务已结束或不可用");
        return;
    }
    if (type != "snapshot" || !msg["tasks"].isArray()) return;
    const int pid = msg["pid"].toInt();
    ULONG peer = 0;
    if (!GetNamedPipeClientProcessId(reinterpret_cast<HANDLE>(socket->socketDescriptor()), &peer)
        || pid <= 0 || peer != ULONG(pid)) {
        socket->abort();
        return;
    }
    socket->setProperty("instance", id);
    Instance info;
    info.id = id;
    info.pid = pid;
    info.clientName = cleanClientName(msg["client_name"].toString());
    if (info.clientName.isEmpty())
        info.clientName = existing.isEmpty() ? parentClient(pid) : live.value(id).clientName;
    info.socket = socket;
    info.heartbeat.start();
    info.capacity = msg["max_concurrency"].toInt();
    info.busy = msg["active_count"].toInt(info.capacity - msg["available_slots"].toInt());
    info.limits = msg["limits"].toObject();
    info.starts = msg["starts_last_hour"].toInt();
    info.limit = msg["max_starts_per_hour"].toInt();
    info.cooldown = msg["cooldown_seconds"].toInt();
    QHash<QString,Task> previous;
    if (const auto old=live.constFind(id); old!=live.cend())
        for (const auto &t : old->tasks) previous.insert(t.id,t);
    const auto tasks = msg["tasks"].toArray();
    for (const auto &value : tasks) {
        auto obj = value.toObject();
        Task t;
        t.id = obj["task_id"].toString();
        if (!validId(t.id)) continue;
        t.instance = id;
        t.pid = pid;
        t.clientName = cleanClientName(obj["client_name"].toString());
        if (t.clientName.isEmpty()) t.clientName = info.clientName;
        t.title = obj["title"].toString().left(120);
        t.tool = obj["tool"].toString();
        t.state = obj["status"].toString();
        t.session = obj["session_id"].toString();
        t.ephemeral = obj["ephemeral"].toBool();
        t.stopping = obj["stopping"].toBool();
        t.finishing = obj["finishing"].toBool();
        t.log = QDir::fromNativeSeparators(obj["log_path"].toString());
        t.cwd = QDir::fromNativeSeparators(obj["cwd"].toString());
        t.worktree = obj["worktree_path"].toString();
        t.started = obj["started_at"].toInteger();
        t.elapsed = obj["elapsed_ms"].toInteger();
        const auto stats = obj["stats"].toObject();
        t.commands = stats["commands"].toInt();
        t.events = stats["events"].toInt();
        t.reported = TokenUsage::fromJson(stats);
        t.error = obj["error_code"].toString();
        const auto old = previous.constFind(t.id);
        if (old!=previous.cend() && old->session==t.session && old->started==t.started) {
            t.settings=old->settings;
            t.cursor=old->cursor;
            if (old->state==t.state) {
                t.nextLookup=old->nextLookup;
                t.attempts=old->attempts;
            }
        } else {
            const auto requested=obj["requested"].toObject();
            t.settings.model=requested["model"].toString().left(120);
            t.settings.effort=requested["effort"].toString().left(24);
            t.settings.sandbox=requested["sandbox"].toString().left(48);
        }
        t.tokens=t.localTokens();
        loadSettings(t);
        info.tasks.push_back(t);
    }
    if (existing.isEmpty())
        recent.removeIf([&](const Task &t){ return t.instance == id; });
    live.insert(id, info);
    emit changed();
}

void Hub::disconnected(QLocalSocket *socket) {
    buffers.remove(socket);
    const QString id = socket->property("instance").toString();
    if (live.contains(id) && live[id].socket == socket) {
        auto tasks = live.take(id).tasks;
        // Older servers list running tasks first, then completed history oldest
        // first. Prepend the unconfirmed tasks last so the cap retains them.
        std::stable_partition(tasks.begin(), tasks.end(), [](const Task &t) { return t.state != "running"; });
        for (auto &task : tasks) {
            pending.remove(task.id);
            if (task.state == "running") {
                task.state = "offline";
                task.stopping = task.finishing = false;
            }
            recent.prepend(std::move(task));
        }
        while (recent.size() > 50) recent.removeLast();
        emit changed();
    }
    socket->deleteLater();
}

QList<Task> Hub::tasks(const QString &instance) const {
    QList<Task> list;
    if (instance.isEmpty()) list = recent;
    for (const auto &i : live)
        if (instance.isEmpty() || instance == i.id) list.append(i.tasks);
    std::sort(list.begin(), list.end(), [](const Task &a, const Task &b) {
        const bool ar = a.state == "running", br = b.state == "running";
        if (ar != br) return ar;
        return a.started != b.started ? a.started > b.started : a.id < b.id;
    });
    return list;
}

bool Hub::cancel(const Task &task) {
    auto it = live.find(task.instance);
    if (it == live.end() || !it->socket || pending.contains(task.id)) return false;
    const auto &list = it->tasks;
    if (std::none_of(list.cbegin(), list.cend(), [&](const Task &t) { return t.id == task.id && t.canCancel(); })) return false;
    QJsonObject cmd{{"type", "cancel"}, {"instance", task.instance}, {"task_id", task.id}};
    if (it->socket->write(QJsonDocument(cmd).toJson(QJsonDocument::Compact) + '\n') < 0) return false;
    pending.insert(task.id);
    QTimer::singleShot(10000, this, [this, id = task.id] {
        if (pending.remove(id)) emit notification("尚未收到取消确认，请检查任务状态");
    });
    return true;
}
