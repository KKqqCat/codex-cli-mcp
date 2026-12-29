#pragma once
#include <QtTest>
#include "quotaseries.h"

inline void testQuotaSeries() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto home=dir.filePath("home");
    const auto cache=dir.filePath("cache");
    const auto folder=home+"/sessions/2021/01/01"; // A resumed, much older session.
    QVERIFY(QDir().mkpath(folder));
    QVERIFY(QDir().mkpath(cache));
    const auto first=folder+"/rollout-old.jsonl", second=folder+"/rollout-new.jsonl";
    const auto now=QDateTime::currentMSecsSinceEpoch()-20000;
    const auto event=[](qint64 time,double used,qint64 reset,QString plan="pro",QString bucket="codex"){
        QJsonObject week{{"window_minutes",10080},{"used_percent",used},{"resets_at",reset}};
        QJsonObject limits{{"limit_id",bucket},{"plan_type",plan},{"primary",week}};
        if (plan=="plus")
            limits["secondary"]=QJsonObject{{"window_minutes",300},{"used_percent",33.5},{"resets_at",reset}};
        const QJsonObject payload{{"type","token_count"},{"rate_limits",limits}};
        return QJsonDocument(QJsonObject{
            {"timestamp",QDateTime::fromMSecsSinceEpoch(time).toUTC().toString(Qt::ISODateWithMs)},
            {"type","event_msg"},{"payload",payload}
        }).toJson(QJsonDocument::Compact)+"\n";
    };
    const auto append=[](const QString &path,const QByteArray &data) {
        QFile out(path);
        QVERIFY(out.open(QIODevice::WriteOnly|QIODevice::Append));
        QCOMPARE(out.write(data),data.size());
    };
    const auto before=event(now-10000,93.5,now/1000-5);
    const auto after=event(now,10,now/1000+50000,"plus");
    const auto later=event(now+1000,11,now/1000+50000,"plus");
    // Force a record to cross the first tail slice and finish a partial line later.
    append(first,before+QByteArray(1024*1024-before.size()/2,'x')+"\n");
    append(second,event(now-31LL*86400000,80,now/1000)+
           event(now-500,89,now/1000+5000,"pro","codex_review")+
           event(now-900,89,now/1000-100)+event(now+800,101,now/1000+50000)+
           "{\"message\":\"secret fixture\"}\n"+after+after+later.left(50));
    QuotaSeries source;
    source.setCacheDirectory(cache);
    auto points=source.scan(home,0);
    for (int i=0; i<4 && source.pending(); ++i) points=source.scan(home,0);
    QVERIFY(!source.pending());
    QVERIFY(!source.cacheError());
    QCOMPARE(points.size(),2);
    QCOMPARE(points.first().time,now-10000);
    QCOMPARE(points.first().windows.first().used,93.5);
    QCOMPARE(points.last().windows.size(),2);
    QCOMPARE(points.last().windows.first().minutes,300);
    QCOMPARE(points.last().windows.last().minutes,10080);
    QCOMPARE(points.last().plan,"plus");
    QCOMPARE(source.scan(home,now).size(),1);
    append(second,later.mid(50));
    points=source.scan(home,0);
    QCOMPARE(points.size(),3);
    QCOMPARE(points.last().time,now+1000);
    QCOMPARE(source.scan(home,0).size(),3);
    QFile index(cache+"/quota-series-v1.json");
    QVERIFY(index.open(QIODevice::ReadOnly));
    const auto bytes=index.readAll();
    QVERIFY(!bytes.contains("rollout-") && !bytes.contains("secret fixture"));
    index.close();
    // Recorded measurements survive rotation, restart and a changed time filter.
    QVERIFY(QFile::remove(first));
    QVERIFY(QFile::remove(second));
    QuotaSeries restored;
    restored.setCacheDirectory(cache);
    QCOMPARE(restored.scan(home,now).size(),2);
    QCOMPARE(restored.scan(home,0).size(),3);
    QVERIFY(restored.scan(dir.filePath("other"),0).isEmpty());
    // A corrupt index must not prevent rebuilding from the available rollouts.
    QVERIFY(index.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QCOMPARE(index.write("{"),1);
    index.close();
    append(first,after);
    QuotaSeries rebuilt;
    rebuilt.setCacheDirectory(cache);
    const auto recovered=rebuilt.scan(home,0);
    QCOMPARE(recovered.size(),1);
    QCOMPARE(recovered.first().time,now);
}
