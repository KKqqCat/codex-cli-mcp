#include "hub.h"

TokenUsage TokenUsage::fromJson(const QJsonObject &usage) {
    const auto count=[&](const char *key) -> qint64 {
        const auto value=usage[key].toInteger(-1);
        return value>=0 && value<=9007199254740991LL ? value : -1;
    };
    TokenUsage t{count("input_tokens"),count("cached_input_tokens"),count("output_tokens"),
                 count("reasoning_output_tokens"),count("total_tokens")};
    // Cached and reasoning tokens are already included in input and output.
    if (t.total<0 && t.input>=0 && t.output>=0 && t.input+t.output<=9007199254740991LL)
        t.total=t.input+t.output;
    return t;
}

bool TokenUsage::complete() const {
    return input>=0 && cached>=0 && output>=0 && reasoning>=0 && total>=0;
}

TokenUsage TokenUsage::withFallback(const TokenUsage &other) const {
    // Do not combine an earlier, partial rollout with a different final usage.
    if ((input>=0 && other.input>=0 && input!=other.input) ||
        (output>=0 && other.output>=0 && output!=other.output) ||
        (total>=0 && other.total>=0 && total!=other.total)) return *this;
    return {input<0 ? other.input : input, cached<0 ? other.cached : cached,
            output<0 ? other.output : output, reasoning<0 ? other.reasoning : reasoning,
            total<0 ? other.total : total};
}

TurnSettings TurnSettings::fromJson(const QJsonObject &p) {
    TurnSettings s;
    const auto policy=p["sandbox_policy"].toObject();
    const auto profile=p["permission_profile"].toObject();
    s.model=p["model"].toString().left(120);
    s.effort=p["effort"].toString(p["reasoning_effort"].toString()).left(24);
    s.sandbox=policy["type"].toString().left(48);
    s.network=profile["network"].toString().left(32);
    if (s.network.isEmpty() && policy["network_access"].isBool())
        s.network=policy["network_access"].toBool() ? "enabled" : "restricted";
    s.approval=p["approval_policy"].toString().left(32);
    s.observed=true;
    return s;
}

namespace {
QString display(const QString &value) { return value.isEmpty() ? "未报告" : value; }

// Old MCP processes only reported input and output. Restrict the fallback to
// the final usage event in this task's own stdout, including ephemeral runs.
TokenUsage completedUsage(const Task &task) {
    const QFileInfo dir(task.log);
    if (!isLocalPath(task.log) ||
        dir.fileName()!=task.id || dir.isSymLink() || dir.isJunction() || !dir.isDir()) return {};
    QFile file(task.log+"/stdout.jsonl");
    if (!isLocalPath(file.fileName()) || !file.open(QIODevice::ReadOnly)) return {};
    constexpr qint64 tail=128*1024;
    const qint64 start=qMax<qint64>(0,file.size()-tail);
    if (!file.seek(start)) return {};
    const auto lines=file.read(tail).split('\n');
    for (qsizetype i=lines.size()-1;i>=(start ? 1 : 0);--i) {
        if (!lines[i].left(128).contains("\"turn.completed\"")) continue;
        const auto obj=QJsonDocument::fromJson(lines[i]).object();
        if (obj["type"].toString()=="turn.completed")
            return TokenUsage::fromJson(obj["usage"].toObject());
    }
    return {};
}

// Resume and fork files can contain copied history. Match the time window,
// then the actual turn and thread IDs. Never use the thread-wide counters.
void findTurn(QFile &file,Task &task) {
    auto &cursor=task.cursor;
    if (cursor.ambiguous) return;
    const auto limit=file.size();
    if (cursor.offset>limit) {
        cursor.offset=0;
        cursor.turnId.clear();
        cursor.usage={};
        cursor.skipping=false;
    }
    if (!file.seek(cursor.offset)) return;
    // Yield between blocks so a large resumed session cannot monopolize the worker.
    const auto initial=cursor.offset;
    constexpr qint64 maxLine=128*1024;
    while (file.pos()<limit) {
        const auto start=file.pos();
        if (start-initial>=8*1024*1024) { cursor.more=true; break; }
        const auto line=file.readLine(maxLine);
        if (line.isEmpty()) break;
        if (!line.endsWith('\n')) {
            if (line.size()<maxLine-1) break; // Retry an unfinished write on the next heartbeat.
            cursor.skipping=true;
            cursor.offset=file.pos();
            continue;
        }
        cursor.offset=file.pos();
        if (cursor.skipping) { cursor.skipping=false; continue; }
        const QByteArrayView prefix=QByteArrayView(line).first(qMin<qsizetype>(256,line.size()));
        if (!prefix.contains("\"turn_context\"") && !prefix.contains("\"token_usage_record\"")) continue;
        const auto obj=QJsonDocument::fromJson(line).object();
        const auto stamp=QDateTime::fromString(obj["timestamp"].toString(),Qt::ISODateWithMs);
        if (!stamp.isValid() || stamp.toMSecsSinceEpoch()<task.started) continue;
        if (stamp.toMSecsSinceEpoch()-task.started>task.elapsed) {
            cursor.offset=start; // A running CLI can have advanced past the most recent snapshot.
            break;
        }
        const auto p=obj["payload"].toObject();
        if ((p.contains("thread_id") && p["thread_id"].toString()!=task.session) ||
            (p.contains("session_id") && p["session_id"].toString()!=task.session)) continue;
        if (obj["type"].toString()=="turn_context") {
            const auto id=p["turn_id"].toString();
            if (id.isEmpty() || id.size()>128) {
                if (cursor.turnId.isEmpty()) task.settings=TurnSettings::fromJson(p);
                continue;
            }
            if (!cursor.turnId.isEmpty() && cursor.turnId!=id) {
                // Two clients can independently resume the same session.
                // An overlapping time window cannot identify either turn.
                cursor.ambiguous=true;
                cursor.usage={};
                task.settings={};
                break;
            }
            task.settings=TurnSettings::fromJson(p);
            cursor.turnId=id;
            if (!task.inheritsHistory() && task.reported.withFallback(cursor.completed).complete()) break;
        }
        if (obj["type"].toString()!="token_usage_record" || cursor.turnId.isEmpty() ||
            p["turn_id"].toString()!=cursor.turnId) continue;
        const auto usage=TokenUsage::fromJson(p["turn_token_usage"].toObject());
        if (usage.total>=0) cursor.usage=usage; // Cumulative for this turn, not a delta.
    }
}
}

QString TurnSettings::accessText() const {
    if (sandbox=="read-only") return "只读";
    if (sandbox=="workspace-write") return "工作区可写";
    if (sandbox=="danger-full-access") return "完全访问";
    if (sandbox=="external-sandbox") return "外部沙箱";
    return display(sandbox);
}

QString TurnSettings::networkText() const {
    if (network=="restricted") return "受限";
    if (network=="enabled") return "允许";
    return display(network);
}

QString TurnSettings::approvalText() const {
    if (approval=="on-request") return "按需申请";
    if (approval=="never") return "不请求审批";
    if (approval=="on-failure") return "失败时申请";
    if (approval=="untrusted") return "非可信操作";
    return display(approval);
}

QString TurnSettings::description() const {
    return QString("%1\n模型  %2\nEffort  %3\n访问权限  %4\n网络  %5\n审批  %6")
        .arg(observed ? "本轮会话记录" : "启动参数，未确认实际设置",display(model),display(effort),
             accessText(),networkText(),approvalText());
}

static void updateFromDisk(Task &task,const QString &home) {
    task.cursor.more=false;
    if (!task.inheritsHistory() && task.state!="running" && !task.cursor.stdoutChecked) {
        task.cursor.stdoutChecked=true;
        if (!task.reported.complete()) task.cursor.completed=completedUsage(task);
    }
    if (task.sessionUrl().isEmpty() || task.started<=0 || home.isEmpty()) return;
    // UUIDv7 contains the original session creation time, including on resume.
    QSet<QString> dates;
    auto addDate=[&](qint64 ms) {
        const auto dt=QDateTime::fromMSecsSinceEpoch(ms);
        dates.insert(dt.toString("yyyy/MM/dd"));
        dates.insert(dt.toUTC().toString("yyyy/MM/dd"));
    };
    addDate(task.started);
    if (task.session.at(14)=='7')
        addDate((task.session.left(8)+task.session.mid(9,4)).toLongLong(nullptr,16));
    for (const auto &day : dates) {
        const QDir dir(home+"/sessions/"+day);
        if (!isLocalPath(dir.path())) continue;
        const auto matches=dir.entryInfoList({"rollout-*-"+task.session+".jsonl"}, QDir::Files|QDir::NoSymLinks);
        for (const auto &match:matches) {
            if (!isLocalPath(match.absoluteFilePath())) continue;
            QFile file(match.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly)) continue;
            findTurn(file,task);
            return;
        }
    }
}

TurnSettings readTurnSettings(const Task &task,const QString &home) {
    Task copy=task;
    do { updateFromDisk(copy,home); } while (copy.cursor.more);
    return copy.settings;
}

TokenUsage readTurnUsage(const Task &task,const QString &home) {
    Task copy=task;
    do { updateFromDisk(copy,home); } while (copy.cursor.more);
    return copy.localTokens();
}

void Hub::loadSettings(Task &task) {
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if (task.nextLookup>now || loading.contains(task.id)) return;
    const bool active=task.state=="running";
    const bool readStdout=!task.inheritsHistory() && !active && !task.cursor.stdoutChecked && !task.reported.complete();
    const bool readSession=!task.cursor.ambiguous && !task.sessionUrl().isEmpty() && (active || task.cursor.more ||
        (task.attempts<4 && (!task.settings.observed || !task.tokens.complete() || !task.attempts)));
    if (!readStdout && !readSession) return;
    if (!task.cursor.more) ++task.attempts;
    task.nextLookup=now+(task.attempts<=4 || task.settings.observed ? 1100 : 15000);
    loading.insert(task.id);
    const auto home=qEnvironmentVariable("CODEX_HOME",QDir::homePath()+"/.codex");
    readers.start([this,snapshot=task,home]() mutable {
        updateFromDisk(snapshot,home);
        QMetaObject::invokeMethod(this,[this,task=std::move(snapshot)]{
            loading.remove(task.id);
            auto it=live.find(task.instance);
            auto &list=it==live.end() ? recent : it->tasks;
            for (auto &t:list) {
                if (t.id==task.id && t.session==task.session && t.started==task.started) {
                    const bool changedMatch=t.cursor.ambiguous!=task.cursor.ambiguous;
                    t.cursor=task.cursor;
                    const auto usage=t.localTokens();
                    const bool refresh=changedMatch || t.settings!=task.settings || t.tokens!=usage;
                    t.settings=task.settings;
                    t.tokens=usage;
                    if (t.cursor.more) t.nextLookup=0;
                    if (t.cursor.more || (task.state=="running" && t.state!="running")) loadSettings(t);
                    if (refresh) emit changed();
                    return;
                }
            }
        },Qt::QueuedConnection);
    });
}
