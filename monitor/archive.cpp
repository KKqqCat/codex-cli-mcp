#include "archive.h"
#include "importer.h"
#include <algorithm>

namespace {
constexpr int maxTasks=10000, maxLine=64*1024;
constexpr qint64 maxFile=32*1024*1024;
const QStringList terminal{"completed","failed","cancelled","offline"};
qint64 startDate() { return QDate::currentDate().addDays(-89).startOfDay().toMSecsSinceEpoch(); }

bool valid(const Task &t, qint64 now) {
    return t.id.size()==36 && !QUuid::fromString(t.id).isNull() && terminal.contains(t.state)
        && t.started>0 && t.started<=now && t.elapsed>=-1 && t.elapsed<=now-t.started+60000;
}

void markAmbiguous(Task &t,bool ambiguous) {
    t.cursor.ambiguous=ambiguous && (t.inheritsHistory() || t.tool.isEmpty());
    if (t.cursor.ambiguous) t.tokens={};
}

// The archive intentionally excludes raw messages, outputs and thread-wide usage.
QByteArray encode(const Task &t) {
    const auto &u=t.tokens;
    const auto &s=t.settings;
    QJsonObject o{{"v",1},{"id",t.id},{"title",t.title.left(120)},{"cwd",t.cwd.left(2048)},{"tool",t.tool.left(32)},
        {"status",t.state},{"session",t.session.left(64)},{"ephemeral",t.ephemeral},{"log",t.log.left(2048)},
        {"started",t.started},{"elapsed",t.elapsed},{"pid",t.pid},{"worktree",t.worktree.left(2048)},
        {"error",t.error.left(64)},{"commands",t.commands},{"events",t.events},
        {"model",s.model.left(120)},{"effort",s.effort.left(24)},{"sandbox",s.sandbox.left(48)},
        {"network",s.network.left(32)},{"approval",s.approval.left(32)},{"observed",s.observed},
        {"input_tokens",u.input},{"cached_input_tokens",u.cached},{"output_tokens",u.output},
        {"reasoning_output_tokens",u.reasoning},{"total_tokens",u.total}};
    const auto client=cleanClientName(t.clientName);
    if (!client.isEmpty()) o.insert("client_name",client);
    if (t.cursor.ambiguous) o.insert("ambiguous_turn",true);
    return QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n';
}

Task decode(const QJsonObject &o) {
    Task t;
    if (o["v"].toInt()!=1 || (o.contains("ambiguous_turn") && !o["ambiguous_turn"].isBool()) ||
        (o.contains("tool") && !o["tool"].isString())) return t;
    t.id=o["id"].toString();
    t.clientName=cleanClientName(o["client_name"].toString());
    t.state=o["status"].toString();
    t.title=o["title"].toString().left(120);
    t.cwd=o["cwd"].toString();
    t.tool=o["tool"].toString();
    t.session=o["session"].toString();
    t.ephemeral=o["ephemeral"].toBool();
    t.log=o["log"].toString();
    t.started=o["started"].toInteger();
    t.elapsed=o["elapsed"].toInteger(-2);
    t.pid=o["pid"].toInt();
    t.worktree=o["worktree"].toString();
    t.error=o["error"].toString().left(64);
    t.commands=o["commands"].toInt();
    t.events=o["events"].toInt();
    t.settings={o["model"].toString(),o["effort"].toString(),o["sandbox"].toString(),
                o["network"].toString(),o["approval"].toString(),o["observed"].toBool()};
    t.tokens=TokenUsage::fromJson(o);
    markAmbiguous(t,o["ambiguous_turn"].toBool());
    return t;
}

Task combine(Task previous, const Task &next) {
    // A sparse legacy log or a disconnect must not replace a confirmed result.
    const bool prefer=(previous.state=="offline" && next.state!="offline") ||
        (next.state!="offline" && !next.tool.isEmpty() && previous.tool.isEmpty());
    Task t=prefer ? next : previous;
    const auto &extra=prefer ? previous : next;
    // Only merge identities from this task. A historical PID may have been reused.
    if (t.clientName.isEmpty()) t.clientName=extra.clientName;
    if (t.title.isEmpty()) t.title=extra.title;
    if (t.cwd.isEmpty()) t.cwd=extra.cwd;
    if (t.session.isEmpty()) t.session=extra.session;
    if (t.tool.isEmpty()) t.tool=extra.tool;
    if (t.log.isEmpty()) t.log=extra.log;
    if (t.pid<=0) t.pid=extra.pid;
    if (t.elapsed<0) t.elapsed=extra.elapsed;
    if (!t.settings.observed && (extra.settings.observed || t.settings.model.isEmpty())) t.settings=extra.settings;
    if (previous.state=="offline" && next.state!="offline") t.tokens=next.tokens;
    else if (previous.state!="offline" && next.state=="offline") t.tokens=previous.tokens;
    else if (next.tokens.total>previous.tokens.total)
        t.tokens=next.tokens.withFallback(previous.tokens);
    else t.tokens=previous.tokens.withFallback(next.tokens);
    // A later sparse snapshot must never resurrect usage from an ambiguous turn.
    markAmbiguous(t,previous.cursor.ambiguous || next.cursor.ambiguous);
    return t;
}
} // namespace

class HistoryArchive::Index {
public:
    explicit Index(const QString &directory)
        : path(QDir(directory).filePath("task-history-v1.jsonl")),
          root(qEnvironmentVariable("CODEX_LOG_DIR",QDir::tempPath()+"/codex-cli-mcp-logs")),
          home(qEnvironmentVariable("CODEX_HOME",QDir::homePath()+"/.codex")) {}

    bool opened=false, readOnly=false, dirty=false, more=false;
    QHash<QString,Task> items;
    TaskImporter importer;
    const QString path,root,home;

    void load(qint64 since) {
        opened=true;
        QFile file(path);
        if (!isLocalPath(path)) { readOnly=true; return; }
        if (!file.exists()) return;
        if (!file.open(QIODevice::ReadOnly) || file.size()>maxFile) { readOnly=true; return; }
        const auto now=QDateTime::currentMSecsSinceEpoch();
        while (!file.atEnd()) {
            const auto bytes=file.readLine(maxLine+1);
            if (!bytes.endsWith('\n')) { readOnly=true; break; }
            auto task=decode(QJsonDocument::fromJson(bytes).object());
            // Only a valid, expired record is eligible for automatic removal.
            // A broken row makes the entire original file read-only.
            if (!valid(task,now)) { readOnly=true; continue; }
            if (task.started<since) { dirty=true; continue; }
            if (items.contains(task.id)) {
                readOnly=true;
                task=combine(items.value(task.id),task);
            }
            items.insert(task.id,task);
            if (items.size()>maxTasks) { readOnly=true; break; }
        }
        if (file.error()!=QFile::NoError) readOnly=true;
    }

    bool update(const QList<Task> &live, bool scan, QList<Task> &out) {
        const qint64 since=startDate();
        const bool initial=!opened;
        if (initial) load(since);
        auto merge=[&](const Task &task){
            if (task.state=="running") {
                const auto old=items.constFind(task.id);
                if (old!=items.cend() && old->state=="offline") {
                    items.remove(task.id);
                    dirty=true;
                }
                return;
            }
            if (!valid(task,QDateTime::currentMSecsSinceEpoch()) || task.started<since) return;
            const auto it=items.constFind(task.id);
            if (it==items.cend()) {
                auto fresh=task;
                markAmbiguous(fresh,task.cursor.ambiguous);
                items.insert(task.id,fresh);
            }
            else {
                auto combined=combine(it.value(),task);
                if (encode(combined)==encode(it.value())) return;
                items.insert(task.id,combined);
            }
            dirty=true;
        };
        for (const auto &t:live) merge(t);
        if (scan) {
            more=false;
            if (isLocalPath(root)) {
                const auto incoming=importer.scan(root,home,since);
                for (const auto &t:incoming) merge(t);
                more=importer.pending();
            }
            if (items.removeIf([since](auto it){return it.value().started<since;})) dirty=true;
        }
        if (!initial && !dirty) return false;
        out=items.values();
        std::sort(out.begin(),out.end(),[](const Task &a,const Task &b){
            return a.started==b.started ? a.id<b.id : a.started>b.started;
        });
        if (readOnly) dirty=false;
        if (dirty) {
            QByteArray data;
            int count=0;
            for (const auto &t:std::as_const(out)) {
                const auto bytes=encode(t);
                if (count>=maxTasks || data.size()+bytes.size()>maxFile || bytes.size()>maxLine) break;
                data+=bytes;
                ++count;
            }
            while (out.size()>count) items.remove(out.takeLast().id);
            if (isLocalPath(path)) {
                QSaveFile file(path);
                if (file.open(QIODevice::WriteOnly) && file.write(data)==data.size() && file.commit()) dirty=false;
            }
        }
        return true;
    }
};

HistoryArchive::HistoryArchive(Hub &h, QObject *parent)
    : QObject(parent), index(std::make_unique<Index>(h.configDirectory())), hub(h) {
    worker.setMaxThreadCount(1);
    connect(&hub,&Hub::changed,this,[this]{collect(false);});
    connect(&timer,&QTimer::timeout,this,&HistoryArchive::refresh);
    timer.start(30000);
    refresh();
}
HistoryArchive::~HistoryArchive() { worker.waitForDone(); }
void HistoryArchive::refresh() { collect(true); }

void HistoryArchive::collect(bool scan) {
    if (scan && scanning) return;
    QHash<QString,QByteArray> latest;
    QList<Task> updates;
    const auto all=hub.tasks();
    for (const auto &t:all) {
        const auto bytes=t.state=="running"?QByteArray("running"):encode(t);
        if (seen.value(t.id)!=bytes) updates.append(t);
        latest.insert(t.id,bytes);
    }
    seen.swap(latest);
    if (!scan && updates.isEmpty()) return;
    if (scan) scanning=true;
    worker.start([this,updates,scan]{
        QList<Task> data;
        const bool publish=index->update(updates,scan,data);
        const bool failed=index->readOnly || index->dirty;
        const bool more=index->more;
        QMetaObject::invokeMethod(this,[this,data=std::move(data),publish,failed,more,scan] {
            if (scan) {
                scanning=false;
                if (more) QTimer::singleShot(200,this,&HistoryArchive::refresh);
            }
            if (publish) { current=data; emit changed(); }
            if (failed && !warned) emit warning("历史索引不可写或文件受损，暂时仅在内存中显示。");
            warned=failed;
        },Qt::QueuedConnection);
    });
}
