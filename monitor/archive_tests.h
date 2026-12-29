#pragma once
#include "archive.h"
#include "usage.h"
#include <QtTest>

inline void testArchive() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto home=qgetenv("CODEX_HOME"),logs=qgetenv("CODEX_LOG_DIR");
    const auto restore=qScopeGuard([home,logs]{
        if (home.isNull()) qunsetenv("CODEX_HOME"); else qputenv("CODEX_HOME",home);
        if (logs.isNull()) qunsetenv("CODEX_LOG_DIR"); else qputenv("CODEX_LOG_DIR",logs);
    });
    QVERIFY(qputenv("CODEX_HOME",dir.path().toUtf8()));
    QVERIFY(qputenv("CODEX_LOG_DIR",dir.filePath("logs").toUtf8()));
    QVERIFY(QDir().mkpath(dir.filePath("logs")));
    const auto path=dir.filePath("task-history-v1.jsonl");
    const auto uuid=[] {return QUuid::createUuid().toString(QUuid::WithoutBraces);};
    const auto instance=uuid(),task=uuid(),cancelled=uuid(),failed=uuid(),old=uuid();
    const auto now=QDateTime::currentMSecsSinceEpoch()-5000;
    const auto example=[&](QString id,QString state,qint64 started) {
        return QJsonObject{{"task_id",id},{"status",state},{"tool","codex_exec"},
            {"started_at",started},{"elapsed_ms",1000},{"title","Preview"},
            {"cwd",dir.path()},{"log_path",dir.filePath("logs/"+id)},
            {"requested",QJsonObject{{"model","example-model"}}},
            {"prompt","PRIVATE_PROMPT"},{"final_message","PRIVATE_OUTPUT"},
            {"error",QJsonObject{{"message","PRIVATE_ERROR"}}}};
    };
    auto running=example(task,"running",now);
    running["client_name"]="Antigravity";
    const auto completedUsage=QJsonObject{{"input_tokens",120},{"cached_input_tokens",70},
                                         {"output_tokens",18},{"reasoning_output_tokens",5}};
    {
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        HistoryArchive archive(hub);
        QSignalSpy warnings(&archive,&HistoryArchive::warning);
        QFile address(dir.filePath("monitor.pipe"));
        QVERIFY(address.open(QIODevice::ReadOnly));
        const auto name=QString::fromLatin1(address.readAll());
        address.close();
        auto send=[&](QLocalSocket &client,const QJsonArray &tasks){
            const QJsonObject msg{{"type","snapshot"},{"instance",instance},
                                  {"client_name","Cursor"},
                                  {"pid",QCoreApplication::applicationPid()},{"tasks",tasks}};
            const auto line=QJsonDocument(msg).toJson(QJsonDocument::Compact)+'\n';
            return client.write(line)==line.size();
        };
        QLocalSocket first;
        first.connectToServer(name);
        QTRY_COMPARE(first.state(),QLocalSocket::ConnectedState);
        QVERIFY(send(first,{running}));
        QTRY_COMPARE(hub.tasks().size(),1);
        first.disconnectFromServer();
        QTRY_COMPARE(archive.tasks().size(),1);
        QCOMPARE(archive.tasks().first().id,task);
        QCOMPARE(archive.tasks().first().clientName,"Antigravity");
        QCOMPARE(archive.tasks().first().state,"offline");
        QVERIFY(!archive.tasks().first().canCancel());

        // The old disconnect is provisional. A reconnect must not leave it in statistics.
        QLocalSocket second;
        second.connectToServer(name);
        QTRY_COMPARE(second.state(),QLocalSocket::ConnectedState);
        QVERIFY(send(second,{running}));
        QTRY_VERIFY(hub.instances().contains(instance));
        QTRY_VERIFY(archive.tasks().isEmpty());
        running["status"]="completed";
        running["stats"]=completedUsage;
        auto error=example(failed,"failed",now-1000);
        error["error_code"]="CLI_FAILED";
        auto stopped=example(cancelled,"cancelled",now-2000);
        stopped["tool"]="codex_resume";
        // Inherited usage may be thread-wide, never count it without a matching turn.
        stopped["stats"]=QJsonObject{{"input_tokens",1000000},{"output_tokens",12}};
        auto expired=example(old,"completed",QDate::currentDate().addDays(-90).startOfDay().toMSecsSinceEpoch());
        const QJsonArray batch{running,error,stopped,expired};
        QVERIFY(send(second,batch));
        QTRY_COMPARE(archive.tasks().size(),3);
        QCOMPARE(archive.tasks().first().state,"completed");
        QCOMPARE(archive.tasks().first().clientName,"Antigravity");
        QCOMPARE(archive.tasks().at(1).clientName,"Cursor");
        QCOMPARE(archive.tasks().first().tokens.total,138);
        QVERIFY(send(second,batch));
        second.disconnectFromServer();
        QTRY_VERIFY(hub.instances().isEmpty());
        QCOMPARE(warnings.size(),0);
    }
    // Restore from disk alone. No live instance, home session or log is available.
    QFile cache(path);
    QVERIFY(cache.open(QIODevice::ReadOnly));
    const auto data=cache.readAll();
    cache.close();
    QCOMPARE(data.count('\n'),3);
    QVERIFY(!data.contains("PRIVATE_"));
    QVERIFY(data.contains("\"client_name\":\"Antigravity\""));
    QVERIFY(!data.contains("\"input_tokens\":1000000"));
    QVERIFY(!data.contains(old.toLatin1()));
    {
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        HistoryArchive archive(hub);
        QTRY_COMPARE(archive.tasks().size(),3);
        const auto &items=archive.tasks();
        QCOMPARE(items.at(0).id,task);
        QCOMPARE(items.at(0).clientName,"Antigravity");
        QCOMPARE(items.at(0).settings.model,"example-model");
        QCOMPARE(items.at(0).tokens.cached,70);
        QCOMPARE(items.at(1).id,failed);
        QCOMPARE(items.at(1).clientName,"Cursor");
        QCOMPARE(items.at(1).error,"CLI_FAILED");
        QCOMPARE(items.at(2).id,cancelled);
        QCOMPARE(items.at(2).tokens.total,-1);
        const auto summary=summarize(items,QDate::currentDate(),7);
        QCOMPARE(summary.count,3);
        QCOMPARE(summary.completed,1);
        QCOMPARE(summary.failed,1);
        QCOMPARE(summary.cancelled,1);
        QCOMPARE(summary.known,1);
        QCOMPARE(summary.sums.total,138);
        QCOMPARE(summary.sums.reasoning,5);
        QCOMPARE(summary.uncached,50);
    }

    // Simulate a pre-upgrade index and an invalid label. Only a matching task
    // record can backfill a client name, even though all tasks share a PID.
    QByteArray older;
    for (const auto &line:data.split('\n')) {
        if (line.isEmpty()) continue;
        auto item=QJsonDocument::fromJson(line).object();
        if (item["id"].toString()==task) item["client_name"]="C:/PRIVATE_CLIENT/token";
        else item.remove("client_name");
        older+=QJsonDocument(item).toJson(QJsonDocument::Compact)+'\n';
    }
    QVERIFY(cache.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QCOMPARE(cache.write(older),older.size());
    cache.close();
    {
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        HistoryArchive archive(hub);
        QTRY_COMPARE(archive.tasks().size(),3);
        for (const auto &item:archive.tasks()) QVERIFY(item.clientName.isEmpty());
        const auto taskRoot=dir.filePath("logs/"+task);
        QVERIFY(QDir().mkpath(taskRoot));
        auto write=[&](const QString &name,const QByteArray &bytes) {
            QFile file(taskRoot+"/"+name);
            return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size();
        };
        running["version"]=1;
        QVERIFY(write("task.json",QJsonDocument(running).toJson()));
        QVERIFY(write(".codex-cli-mcp","finished\n"));
        archive.refresh();
        QTRY_COMPARE(archive.tasks().first().clientName,"Antigravity");
        QCOMPARE(archive.tasks().size(),3);
        QVERIFY(archive.tasks().at(1).clientName.isEmpty());
        QVERIFY(archive.tasks().at(2).clientName.isEmpty());
        // An older copy of the same metadata must not erase the known label.
        running.remove("client_name");
        QVERIFY(write("task.json",QJsonDocument(running).toJson()));
        archive.refresh();
    }
    QVERIFY(cache.open(QIODevice::ReadOnly));
    const auto merged=cache.readAll();
    cache.close();
    QVERIFY(!merged.contains("PRIVATE_"));
    QCOMPARE(merged.count("\"client_name\":\"Antigravity\""),1);

    auto save=[](const QString &where,const QByteArray &bytes) {
        QFile file(where);
        return QDir().mkpath(QFileInfo(where).absolutePath()) && file.open(QIODevice::WriteOnly) &&
               file.write(bytes)==bytes.size();
    };
    auto line=[](const QJsonObject &o) {return QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n';};
    const auto valid=QJsonDocument::fromJson(merged.split('\n').first()).object();
    auto expired=valid;
    expired["id"]=uuid();
    expired["started"]=QDate::currentDate().addDays(-91).startOfDay().toMSecsSinceEpoch();
    for (const auto &invalid:QList<QJsonObject>{
             QJsonObject{{"v",1},{"id",uuid()},{"started",now},{"elapsed",10}},
             QJsonObject{{"v",1},{"id",uuid()},{"status","completed"},{"elapsed",10}},
             QJsonObject{{"v",1},{"id",uuid()},{"status","failed"},{"started",now+3600000},{"elapsed",10}}}) {
        const auto damaged=line(valid)+line(invalid)+line(expired);
        QVERIFY(save(path,damaged));
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        HistoryArchive archive(hub);
        QSignalSpy warnings(&archive,&HistoryArchive::warning);
        QTRY_COMPARE(warnings.size(),1);
        QCOMPARE(archive.tasks().size(),1);
        QCOMPARE(archive.tasks().first().id,task);
        QVERIFY(cache.open(QIODevice::ReadOnly));
        QCOMPARE(cache.readAll(),damaged);
        cache.close();
    }

    // A second turn in the same interval invalidates even an earlier cached total.
    const auto resumed=uuid(),session=uuid();
    auto stale=valid;
    stale["id"]=resumed;
    stale["tool"]="codex_resume";
    stale["session"]=session;
    QVERIFY(save(path,line(stale)+line(expired)));
    auto meta=example(resumed,"completed",now);
    meta["version"]=1;
    meta["session_id"]=session;
    meta["tool"]="codex_resume";
    const auto root=dir.filePath("logs/"+resumed+"/");
    QVERIFY(save(root+"task.json",line(meta)));
    QVERIFY(save(root+".codex-cli-mcp","finished\n"));
    const auto stamp=QDateTime::fromMSecsSinceEpoch(now+500).toUTC();
    const auto rollout=dir.filePath("sessions/"+stamp.toString("yyyy/MM/dd")+"/rollout-test-"+session+".jsonl");
    auto record=[&](QString type,QString turn) {
        return line({{"timestamp",stamp.toString(Qt::ISODateWithMs)},{"type",type},
                     {"payload",QJsonObject{{"turn_id",turn},{"thread_id",session},{"turn_token_usage",completedUsage}}}});
    };
    const auto oneTurn=record("turn_context","one")+record("token_usage_record","one");
    for (const auto &sample:QList<QByteArray>{oneTurn+record("turn_context","two"),oneTurn}) {
        QVERIFY(save(rollout,sample));
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        HistoryArchive archive(hub);
        QTRY_COMPARE(archive.tasks().size(),2);
        for (const auto &item:archive.tasks()) {
            if (item.id==resumed) {
                QVERIFY(item.cursor.ambiguous);
                QCOMPARE(item.tokens.total,-1);
            } else {
                QCOMPARE(item.id,task);
                QCOMPARE(item.tokens.total,138);
            }
        }
        QVERIFY(cache.open(QIODevice::ReadOnly));
        const auto contents=cache.readAll();
        cache.close();
        QVERIFY(contents.contains("\"ambiguous_turn\":true"));
        QVERIFY(!contents.contains(expired["id"].toString().toLatin1()));
    }
}
