#pragma once
#include "importer.h"
#include <QtTest>

inline void testImporter() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto id=[] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
    const auto save=[](const QString &path,const QByteArray &data) {
        QFile file(path);
        return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
            && file.write(data)==data.size();
    };
    const auto json=[](const QJsonObject &obj){ return QJsonDocument(obj).toJson(QJsonDocument::Compact)+'\n'; };
    const auto taskId=id(), session=id(), oldId=id(), oldSession=id();
    const QString root=dir.filePath("logs"), current=root+"/"+taskId, legacy=root+"/"+oldId;
    const qint64 now=QDateTime::currentMSecsSinceEpoch();
    const QJsonObject stats{{"commands",3},{"input_tokens",10000},{"output_tokens",300}};
    QJsonObject meta{{"version",1},{"task_id",taskId},{"session_id",session},{"status","completed"},
                     {"client_name","Antigravity"},
                     {"title","  单行   标题\nignored"},{"pid",123},{"tool","codex_resume"},
                     {"started_at",now-5000},{"elapsed_ms",4500},{"cwd",dir.path()},{"stats",stats},
                     {"requested",QJsonObject{{"model","requested"}}},{"log_path","//untrusted/log"}};
    QVERIFY(save(current+"/task.json",json(meta)));
    TaskImporter importer;
    QVERIFY(importer.scan(root,dir.path(),0).isEmpty()); // No finished marker yet.
    QVERIFY(save(current+"/.codex-cli-mcp","finished\n"));
    auto batch=importer.scan(root,dir.path(),0);
    QCOMPARE(batch.size(),1);
    QCOMPARE(batch.first().log,current);
    QCOMPARE(batch.first().clientName,"Antigravity");
    QCOMPARE(batch.first().settings.model,"requested");
    QCOMPARE(batch.first().title,"单行 标题");
    QCOMPARE(batch.first().tokens.total,-1);
    QVERIFY(importer.scan(root,dir.path(),0).isEmpty());

    auto rollout=[&](const QString &thread,qint64 stamp){
        const auto dt=QDateTime::fromMSecsSinceEpoch(stamp).toUTC();
        const auto record=[&](QString type,QJsonObject payload) {
            payload["turn_id"]="selected";
            return json({{"timestamp",dt.toString(Qt::ISODateWithMs)},{"type",type},{"payload",payload}});
        };
        const QJsonObject item{{"type","UserMessage"},{"content",QJsonArray{QJsonObject{{"text","first line\nprivate body"}}}}};
        const QJsonObject usage{{"input_tokens",300},{"cached_input_tokens",230},{"output_tokens",50},{"reasoning_output_tokens",6}};
        const auto data=record("turn_context",{{"model","observed"},{"cwd",dir.path()}})+
            record("event_msg",{{"type","item_completed"},{"item",item},{"thread_id",thread}})+
            record("token_usage_record",{{"thread_id",thread},{"turn_token_usage",usage},{"thread_token_usage",stats}})+
            record("token_usage_record",{{"thread_id",id()},{"turn_token_usage",stats}});
        return save(dir.filePath("sessions/"+dt.toString("yyyy/MM/dd")+"/rollout-test-"+thread+".jsonl"),data);
    };
    QVERIFY(rollout(session,now-1000));
    batch=importer.scan(root,dir.path(),0);
    QCOMPARE(batch.size(),1);
    QCOMPARE(batch.first().settings.model,"observed");
    QCOMPARE(batch.first().clientName,"Antigravity");
    QCOMPARE(batch.first().tokens.total,350);
    QCOMPARE(batch.first().tokens.cached,230);
    QCOMPARE(batch.first().title,"单行 标题");
    QVERIFY(!importer.pending());
    QVERIFY(importer.scan(root,dir.path(),0).isEmpty());

    // An old JSONL stream does not identify the originating tool.
    const auto stream=json({{"type","thread.started"},{"thread_id",oldSession}})+
                      json({{"type","turn.completed"},{"usage",stats}});
    QVERIFY(save(legacy+"/stdout.jsonl",stream));
    const auto marker=legacy+"/.codex-cli-mcp";
    QVERIFY(save(marker,"finished\n"));
    batch=importer.scan(root,dir.path(),0);
    QCOMPARE(batch.size(),1);
    QCOMPARE(batch.first().id,oldId);
    QCOMPARE(batch.first().state,"completed");
    QVERIFY(batch.first().tool.isEmpty());
    QVERIFY(batch.first().clientName.isEmpty());
    QCOMPARE(batch.first().tokens.total,-1);
    QVERIFY(rollout(oldSession,QFileInfo(marker).lastModified().toMSecsSinceEpoch()));
    batch=importer.scan(root,dir.path(),0);
    QCOMPARE(batch.size(),1);
    QCOMPARE(batch.first().title,"first line");
    QVERIFY(batch.first().clientName.isEmpty());
    QCOMPARE(batch.first().cwd,dir.path());
    QCOMPARE(batch.first().tokens.total,350);

    // Malformed and mismatched metadata must not be treated as legacy logs.
    for (const auto &bad:QList<QByteArray>{json(meta),"{",QByteArray(150000,'x')}) {
        const auto folder=root+"/"+id();
        QVERIFY(save(folder+"/task.json",bad));
        QVERIFY(save(folder+"/stdout.jsonl",stream));
        QVERIFY(save(folder+"/.codex-cli-mcp","finished\n"));
    }
    QVERIFY(importer.scan(root,dir.path(),0).isEmpty());
    QVERIFY(importer.scan("//untrusted/log",dir.path(),0).isEmpty());
    TaskImporter recent;
    QVERIFY(recent.scan(root,dir.path(),now+60000).isEmpty());

    // A shared PID cannot identify older tasks. Reject untrusted metadata labels.
    for (const auto &client:QStringList{QString(),"C:/PRIVATE_CLIENT/token"}) {
        auto record=meta;
        const auto next=id(),folder=root+"/"+next;
        record["task_id"]=next;
        if (client.isEmpty()) record.remove("client_name");
        else record["client_name"]=client;
        QVERIFY(save(folder+"/task.json",json(record)));
        QVERIFY(save(folder+"/.codex-cli-mcp","finished\n"));
        batch=importer.scan(root,dir.path(),0);
        QCOMPARE(batch.size(),1);
        QCOMPARE(batch.first().pid,123);
        QVERIFY(batch.first().clientName.isEmpty());
    }

    QSet<QString> remaining;
    for (int i=0;i<19;++i) {
        const auto task=id(), folder=root+"/"+task;
        remaining.insert(task);
        meta["task_id"]=task;
        meta["ephemeral"]=true;
        meta["tool"]="codex_exec";
        meta["status"]="cancelled";
        QVERIFY(save(folder+"/task.json",json(meta)));
        QVERIFY(save(folder+"/.codex-cli-mcp","finished\n"));
    }
    int passes=0;
    do {
        QVERIFY(++passes<=3);
        for (const auto &task:importer.scan(root,dir.path(),0)) {
            QVERIFY(remaining.remove(task.id));
            QCOMPARE(task.state,"cancelled");
            QVERIFY(task.sessionUrl().isEmpty());
            QCOMPARE(task.tokens.total,10300);
        }
    } while (importer.pending());
    QVERIFY(passes>1 && remaining.isEmpty());

    // A second turn in the same session and time window makes a resumed
    // task ambiguous. Do not assign its usage to either client.
    const auto stamp=QDateTime::fromMSecsSinceEpoch(now-1000).toUTC();
    QFile overlapping(dir.filePath("sessions/"+stamp.toString("yyyy/MM/dd")+"/rollout-test-"+session+".jsonl"));
    QVERIFY(overlapping.open(QIODevice::Append));
    QVERIFY(overlapping.write(json({{"timestamp",stamp.toString(Qt::ISODateWithMs)},{"type","turn_context"},
        {"payload",QJsonObject{{"thread_id",session},{"turn_id","second"}}}}))>0);
    overlapping.close();
    TaskImporter check;
    bool found=false;
    do {
        for (const auto &item:check.scan(root,dir.path(),0)) {
            if (item.id!=taskId) continue;
            QVERIFY(item.cursor.ambiguous);
            QCOMPARE(item.tokens.total,-1);
            found=true;
        }
    } while (check.pending());
    QVERIFY(found);
}
