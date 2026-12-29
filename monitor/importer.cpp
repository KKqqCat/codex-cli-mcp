#include "importer.h"

namespace {
constexpr qint64 maxLine=128*1024, maxRollout=64*1024*1024;
bool validId(const QString &value) {
    static const QRegularExpression pattern(R"(^[a-fA-F0-9]{8}(?:-[a-fA-F0-9]{4}){3}-[a-fA-F0-9]{12}\z)");
    return pattern.match(value).hasMatch();
}

QString localPath(QString value) {
    value=QDir::fromNativeSeparators(value);
    if (value.startsWith("//?/") && value.mid(5,2)==":/") value.remove(0,4);
    return !value.isEmpty() && value.size()<=32767 && isLocalPath(value) ? value : QString();
}

QString titleLine(const QString &text) {
    auto title=text.left(400).trimmed().section('\n',0,0).section('\r',0,0).simplified().left(120);
    if (!title.isEmpty() && title.back().isHighSurrogate()) title.chop(1);
    return title;
}

bool loadMetadata(QFile &file, Task &task) {
    if (file.size()<=0 || file.size()>maxLine) return false;
    const auto data=file.read(maxLine);
    if (data.size()!=file.size() || !data.isValidUtf8()) return false;
    const auto obj=QJsonDocument::fromJson(data).object();
    if (obj["version"].toInt()!=1 || obj["task_id"].toString()!=task.id) return false;
    task.state=obj["status"].toString();
    if (task.state!="completed" && task.state!="failed" && task.state!="cancelled") return false;
    task.tool=obj["tool"].toString();
    if (task.tool!="codex_exec" && task.tool!="codex_review" && !task.inheritsHistory()) return false;
    task.started=obj["started_at"].toInteger();
    task.elapsed=obj["elapsed_ms"].toInteger(-1);
    task.ephemeral=obj["ephemeral"].toBool();
    task.pid=qMax(0,obj["pid"].toInt());
    task.clientName=cleanClientName(obj["client_name"].toString());
    task.session=obj["session_id"].toString();
    if (!validId(task.session)) task.session.clear();
    task.title=titleLine(obj["title"].toString());
    task.cwd=localPath(obj["cwd"].toString());
    task.worktree=localPath(obj["worktree_path"].toString());
    task.error=obj["error_code"].toString().left(64);
    const auto requested=obj["requested"].toObject(), stats=obj["stats"].toObject();
    task.settings.model=requested["model"].toString().left(120);
    task.settings.effort=requested["effort"].toString().left(24);
    task.settings.sandbox=requested["sandbox"].toString().left(48);
    task.commands=qMax(0,stats["commands"].toInt());
    task.events=qMax(0,stats["events"].toInt());
    if (!task.inheritsHistory()) task.reported=TokenUsage::fromJson(stats);
    return true;
}

// Old stdout files have no tool name, so even a turn.completed counter may
// include an entire resumed thread. Only take identity and terminal events.
bool loadLegacy(QFile &file, Task &task, qint64 finished) {
    task.started=QFileInfo(task.log).birthTime().toMSecsSinceEpoch();
    task.elapsed=finished-task.started;
    task.state="offline";
    const auto head=file.read(maxLine).split('\n');
    for (const auto &line : head) {
        if (!line.left(128).contains("\"thread.started\"")) continue;
        const auto obj=QJsonDocument::fromJson(line).object();
        if (obj["type"].toString()=="thread.started") {
            task.session=obj["thread_id"].toString();
            if (!validId(task.session)) return false;
            break;
        }
    }
    const auto offset=qMax<qint64>(0,file.size()-maxLine);
    if (!file.seek(offset)) return false;
    const auto tail=file.read(maxLine).split('\n');
    for (qsizetype i=tail.size()-1;i>=(offset ? 1 : 0);--i) {
        if (!tail.at(i).left(128).contains("\"turn.")) continue;
        const auto type=QJsonDocument::fromJson(tail.at(i)).object()["type"].toString();
        if (type=="turn.completed" || type=="turn.failed") {
            task.state=type=="turn.completed" ? "completed" : "failed";
            break;
        }
    }
    return !task.session.isEmpty() || task.state!="offline";
}

// Restrict lookup to the session's date and the task's local/UTC start dates.
QString findRollout(const QString &home, const QString &session, qint64 started) {
    if (home.isEmpty() || !validId(session)) return {};
    QSet<QString> dates;
    auto add=[&](qint64 timestamp){
        const auto dt=QDateTime::fromMSecsSinceEpoch(timestamp);
        dates.insert(dt.toString("yyyy/MM/dd"));
        dates.insert(dt.toUTC().toString("yyyy/MM/dd"));
    };
    add(started);
    if (session.at(14)=='7') add((session.left(8)+session.mid(9,4)).toLongLong(nullptr,16));
    for (const auto &date : dates) {
        const QString dir=home+"/sessions/"+date;
        if (!isLocalPath(dir)) continue;
        const auto names=QDir(dir).entryList({"rollout-*-"+session+".jsonl"},QDir::Files|QDir::NoSymLinks);
        if (names.size()!=1) continue;
        const auto path=dir+"/"+names.first();
        if (isLocalPath(path)) return path;
    }
    return {};
}

// Match a unique turn by time, thread and turn_id. Responses and developer
// context are not suitable task titles. Read only the UserMessage item.
qint64 enrich(const QString &path,Task &task) {
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) return 0;
    const auto end=file.size(), start=qMax<qint64>(0,end-maxRollout);
    if (!file.seek(start)) return 0;
    bool skipping=start!=0;
    QString turn,title,cwd;
    TurnSettings settings;
    TokenUsage usage;
    while (file.pos()<end) {
        const auto line=file.readLine(maxLine);
        if (line.isEmpty()) break;
        const bool partial=!line.endsWith('\n');
        const bool skip=skipping || partial;
        skipping=partial;
        if (skip) continue;
        const auto prefix=QByteArrayView(line).first(qMin<qsizetype>(512,line.size()));
        if (!prefix.contains("\"turn_context\"") && !prefix.contains("\"token_usage_record\"") &&
            (!task.title.isEmpty() || !prefix.contains("\"UserMessage\""))) continue;
        const auto obj=QJsonDocument::fromJson(line).object();
        const auto date=QDateTime::fromString(obj["timestamp"].toString(),Qt::ISODateWithMs);
        if (!date.isValid()) continue;
        const auto delta=date.toMSecsSinceEpoch()-task.started;
        if (delta<0 || delta>task.elapsed) continue;
        const auto p=obj["payload"].toObject();
        if ((p.contains("thread_id") && p["thread_id"].toString()!=task.session) ||
            (p.contains("session_id") && p["session_id"].toString()!=task.session)) continue;
        const auto id=p["turn_id"].toString();
        if (id.isEmpty() || id.size()>128) continue;
        const auto type=obj["type"].toString();
        if (type=="turn_context") {
            if (!turn.isEmpty() && turn!=id) {
                task.cursor.ambiguous=true;
                return file.pos()-start;
            }
            turn=id;
            settings=TurnSettings::fromJson(p);
            cwd=localPath(p["cwd"].toString());
        } else if (id==turn && type=="token_usage_record") {
            const auto current=TokenUsage::fromJson(p["turn_token_usage"].toObject());
            if (current.total>=0) usage=current;
        } else if (id==turn && type=="event_msg" && p["type"].toString()=="item_completed" &&
                   title.isEmpty() && task.title.isEmpty()) {
            const auto item=p["item"].toObject();
            if (item["type"].toString()!="UserMessage") continue;
            for (const auto &part : item["content"].toArray()) {
                title=titleLine(part.toObject()["text"].toString());
                if (!title.isEmpty()) break;
            }
        }
    }
    if (settings.observed) task.settings=settings;
    if (task.cwd.isEmpty()) task.cwd=cwd;
    if (task.title.isEmpty()) task.title=title;
    task.cursor.usage=usage;
    return file.pos()-start;
}
}

QList<Task> TaskImporter::scan(const QString &logRoot,const QString &home,qint64 sinceMs) {
    more=false;
    QList<Task> records;
    const auto root=localPath(logRoot);
    if (root.isEmpty() || !QFileInfo(root).isDir()) return records;
    const auto base=localPath(home);
    auto &cache=roots[root];
    const qint64 now=QDateTime::currentMSecsSinceEpoch();
    int count=0;
    qint64 bytes=0;
    QSet<QString> seen;
    const auto directories=QDir(root).entryList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks);
    for (const auto &id : directories) {
        if (!validId(id)) continue;
        const auto log=root+"/"+id;
        if (!isLocalPath(log)) continue;
        const QString done=log+"/.codex-cli-mcp", json=log+"/task.json", out=log+"/stdout.jsonl";
        if (!isLocalPath(done) || !isLocalPath(json)) continue;
        const QFileInfo marker(done);
        const auto ended=marker.lastModified().toMSecsSinceEpoch();
        if (!marker.isFile() || marker.size()>32 || ended<sinceMs) continue;
        const bool hasRecord=QFileInfo::exists(json);
        if (!hasRecord && !isLocalPath(out)) continue;
        const QFileInfo source(hasRecord ? json : out);
        if (!source.isFile()) continue;
        seen.insert(id);
        Stamp stamp;
        stamp.metadata=hasRecord;
        stamp.marker=ended;
        stamp.modified=source.lastModified().toMSecsSinceEpoch();
        stamp.size=source.size();
        auto setRollout=[&](const QString &session,qint64 started) {
            stamp.rollout=findRollout(base,session,started);
            if (stamp.rollout.isEmpty()) return;
            const QFileInfo file(stamp.rollout);
            stamp.rolloutSize=file.size();
            stamp.rolloutModified=file.lastModified().toMSecsSinceEpoch();
        };
        const auto old=cache.constFind(id);
        if (old!=cache.cend()) {
            if (old->complete) {
                stamp.rollout=old->stamp.rollout;
                stamp.rolloutSize=old->stamp.rolloutSize;
                stamp.rolloutModified=old->stamp.rolloutModified;
            } else setRollout(old->session,old->started);
            if (old->stamp==stamp) continue;
            stamp.rollout.clear();
            stamp.rolloutSize=stamp.rolloutModified=0;
        }
        if (count++>=16 || bytes>=maxRollout) { more=true; break; }
        QFile flag(done), file(source.filePath());
        Task task;
        task.id=id;
        task.log=log; // Never follow a log_path supplied in the record.
        if (!flag.open(QIODevice::ReadOnly) || flag.read(33).trimmed()!="finished" ||
            !file.open(QIODevice::ReadOnly) ||
            !(hasRecord ? loadMetadata(file,task) : loadLegacy(file,task,ended)) ||
            task.started<=0 || task.started>now+60000 || task.elapsed<0 || task.elapsed>now-task.started+60000) {
            cache.insert(id,{stamp,{},0,true});
            continue;
        }
        if (!task.ephemeral) setRollout(task.session,task.started);
        bytes+=enrich(stamp.rollout,task);
        task.tokens=task.localTokens();
        const bool complete=task.ephemeral || task.session.isEmpty() || (task.tokens.complete() && task.settings.observed);
        cache.insert(id,{stamp,task.session,task.started,complete});
        if (task.started>=sinceMs) records.append(task);
    }
    if (!more) cache.removeIf([&](const auto &it){ return !seen.contains(it.key()); });
    return records;
}
