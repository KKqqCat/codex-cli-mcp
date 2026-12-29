#include <QtTest>
#include "panel.h"
#include "details.h"
#include "art.h"
#include "quota.h"
#include "archive.h"
#include "archive_tests.h"
#include "usage.h"
#include "quota_series_tests.h"
#include "importer_tests.h"

class MonitorTest final : public QObject {
    Q_OBJECT
public:
    static void initMain() { Art::configureTextRendering(); }
private:
    QUrl captured;
    const QString bin = QCoreApplication::applicationDirPath();

    static QProcessEnvironment envFor(const QTemporaryDir &dir) {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("CODEX_MONITOR_DIR", dir.path());
        env.insert("CODEX_LOG_DIR", dir.filePath("logs"));
        env.remove("CODEX_CLI_MCP_CHILD");
        env.remove("CODEX_MCP_CLIENT_NAME");
        return env;
    }
    static auto useTempHome(const QTemporaryDir &dir) {
        const auto home=qgetenv("CODEX_HOME");
        const auto logs=qgetenv("CODEX_LOG_DIR");
        qputenv("CODEX_LOG_DIR",dir.filePath("logs").toUtf8());
        qputenv("CODEX_HOME",dir.path().toUtf8());
        return qScopeGuard([home,logs]{
            if(logs.isNull()) qunsetenv("CODEX_LOG_DIR"); else qputenv("CODEX_LOG_DIR",logs);
            if(home.isNull()) qunsetenv("CODEX_HOME"); else qputenv("CODEX_HOME",home);
        });
    }
    void shot(QWidget &window, const QString &name) {
        QTest::qWait(100);
        QVERIFY(window.grab().save(bin+"/"+name+".png"));
    }
    static void click(QWidget *widget, const QString &name) {
        auto *button = widget->findChild<QAbstractButton*>(name);
        QVERIFY2(button, qPrintable(name));
        QTRY_VERIFY2_WITH_TIMEOUT(button->isEnabled() && button->isVisible(), qPrintable(name), 1500);
        QTest::mouseClick(button,Qt::LeftButton);
        QTest::qWait(40);
    }
    static Task getTask(Hub &hub, const QString &id) {
        for (const auto &t : hub.tasks()) if (id==t.id) return t;
        return {};
    }
    static QByteArray quotaEvent(qint64 time,QString plan,bool dual,QString bucket="codex") {
        const auto seconds=time/1000;
        QJsonObject week{{"window_minutes",10080},{"used_percent",7},{"resets_at",seconds+303000}};
        QJsonObject hour{{"window_minutes",300},{"used_percent",26.5},{"resets_at",seconds+12960}};
        QJsonObject limits{{"limit_id",bucket},{"plan_type",plan},{"primary",week}};
        if (dual) limits["secondary"]=hour;
        const QJsonObject payload{{"type","token_count"},{"rate_limits",limits}};
        return QJsonDocument(QJsonObject{
            {"timestamp",QDateTime::fromMSecsSinceEpoch(time).toUTC().toString(Qt::ISODateWithMs)},
            {"type","event_msg"},{"payload",payload}
        }).toJson(QJsonDocument::Compact)+"\n";
    }
    static void append(const QString &file,const QByteArray &record) {
        QVERIFY(QDir().mkpath(QFileInfo(file).absolutePath()));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::Append));
        QCOMPARE(f.write(record),record.size());
    }
    static QByteArray readFile(const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return file.readAll();
    }
public slots:
    void capture(const QUrl &url) { captured = url; }

private slots:
    void initTestCase() {
        qApp->setStyle("Fusion");
        qApp->setFont(Art::font(13));
        qApp->setWindowIcon(Art::logo());
        qApp->setStyleSheet(Art::styleSheet());
        qApp->setQuitOnLastWindowClosed(false);
        QDesktopServices::setUrlHandler("codex",this,"capture");
        QDesktopServices::setUrlHandler("file",this,"capture");
    }

    void grayscaleText() {
        // A black-on-white sample isolates RGB fringing from the UI's accent colors.
        QLabel sample("每小时启动上限 60");
        sample.setStyleSheet("background:white; color:black;");
        for (auto weight : {QFont::Normal,QFont::Bold}) {
            sample.setFont(Art::font(weight==QFont::Normal ? 14 : 16,weight));
            sample.adjustSize();
            const auto pixels=sample.grab().toImage().convertToFormat(QImage::Format_RGB32);
            int blended=0;
            for (int y=0; y<pixels.height(); ++y) {
                const auto *line=reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
                for (int x=0; x<pixels.width(); ++x) {
                    const auto pixel=line[x];
                    if (qRed(pixel)!=qGreen(pixel) || qGreen(pixel)!=qBlue(pixel))
                        QFAIL("Unexpected colored edge on monochrome text");
                    if (qRed(pixel)>0 && qRed(pixel)<255) ++blended;
                }
            }
            QVERIFY2(blended>0,"Expected antialiased glyph edges");
        }
    }

    void historicalQuota() { testQuotaSeries(); }
    void importTaskHistory() { testImporter(); }

    void localQuotaWindows() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LocalQuota source;
        const auto now=QDateTime::currentMSecsSinceEpoch()-20000;
        const auto a=dir.filePath("sessions/2026/10/01/rollout-one.jsonl");
        const auto b=dir.filePath("sessions/2025/04/09/rollout-other.jsonl");
        QVERIFY(!source.scan(dir.path()).time);
        append(a,quotaEvent(now,"prolite",false));
        auto first=source.scan(dir.path());
        QCOMPARE(first.planLabel(),"PRO LITE");
        QCOMPARE(first.windows.size(),1);
        auto week=first.windows.first();
        QCOMPARE(week.label(),"周额度");
        QCOMPARE(week.remaining(now/1000),"93%");
        QCOMPARE(week.remaining(week.reset),"等待更新");
        // The latest event can be in an older resumed session. Ignore other buckets.
        append(b,quotaEvent(now+1000,"plus",true));
        append(a,quotaEvent(now+2000,"ignored",true,"codex_other")+"{bad}\n");
        auto second=source.scan(dir.path());
        QCOMPARE(second.planLabel(),"PLUS");
        QCOMPARE(second.windows.size(),2);
        QCOMPARE(second.windows[0].label(),"5 小时额度");
        QCOMPARE(second.windows[0].remaining(now/1000),"73.5%");
        QCOMPARE(second.windows[1].minutes,10080);
        const auto partial=quotaEvent(now+3000,"pro",false);
        append(b,partial.left(40));
        QCOMPARE(source.scan(dir.path()).plan,"plus");
        append(b,partial.mid(40)+QByteArray(65400,'x')+"\n");
        auto last=source.scan(dir.path());
        QCOMPARE(last.plan,"pro");
        QCOMPARE(last.windows.size(),1);
        append(b,quotaEvent(now+4000,"",false));
        QCOMPARE(source.scan(dir.path()).planLabel(),"套餐未报告");
    }

    void savedUsageFallback() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Task task;
        task.id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        task.log=dir.filePath(task.id);
        task.ephemeral=true;
        task.state="completed";
        task.reported=TokenUsage::fromJson({{"input_tokens",140},{"output_tokens",30}});
        append(task.log+"/stdout.jsonl",
            R"({"type":"turn.completed","usage":{"input_tokens":140,"cached_input_tokens":120,"output_tokens":30,"reasoning_output_tokens":9}})" "\n");
        const auto usage=readTurnUsage(task,dir.path());
        QCOMPARE(usage.total,170);
        QCOMPARE(usage.cached,120);
        QCOMPARE(usage.reasoning,9);
        QCOMPARE(Art::tokens(-1),"—");
        QCOMPARE(Art::tokens(0),"0");
    }

    void inheritedUsage() {
        for (const auto &tool:{"codex_resume","codex_fork"}) {
            Task task;
            task.tool=tool;
            task.reported={3297069,3222932,15604,2650,3312673};
            task.cursor.completed=task.reported;
            QCOMPARE(task.localTokens().total,-1);
            task.cursor.usage={1261939,1247391,3199,263,1265138};
            QCOMPARE(task.localTokens().total,1265138);
            QCOMPARE(task.localTokens().input-task.localTokens().cached,14548);
            task.cursor.usage.reasoning=-1;
            QCOMPARE(task.localTokens().reasoning,-1);
        }
    }

    void overlappingTurns() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto now=QDateTime::currentDateTimeUtc();
        Task task;
        task.tool="codex_resume";
        task.session=QUuid::createUuid().toString(QUuid::WithoutBraces);
        task.started=now.toMSecsSinceEpoch();
        task.elapsed=1000;
        task.reported.total=500000;
        const auto file=dir.filePath("sessions/"+now.toString("yyyy/MM/dd")+"/rollout-test-"+task.session+".jsonl");
        auto event=[&](const QString &type,const QString &turn,const QString &thread) {
            QJsonObject payload{{"turn_id",turn},{"thread_id",thread},{"turn_token_usage",QJsonObject{{"total_tokens",600}}}};
            append(file,QJsonDocument(QJsonObject{{"timestamp",now.toString(Qt::ISODateWithMs)},
                {"type",type},{"payload",payload}}).toJson(QJsonDocument::Compact)+'\n');
        };
        event("turn_context","one",task.session);
        event("token_usage_record","one",task.session);
        event("turn_context","other","another-thread");
        event("turn_context","one",task.session);
        QCOMPARE(readTurnUsage(task,dir.path()).total,600);
        event("turn_context","two",task.session);
        event("token_usage_record","two",task.session);
        QCOMPARE(readTurnUsage(task,dir.path()).total,-1);
        QVERIFY(!readTurnSettings(task,dir.path()).observed);
    }

    // Opt-in offline smoke check against an existing task. No CLI or network call.
    void verifyLocalFiles() {
        const auto dir=qEnvironmentVariable("MONITOR_VERIFY_USAGE");
        if (dir.isEmpty()) QSKIP("No local task selected");
        const auto home=qEnvironmentVariable("CODEX_HOME",QDir::homePath()+"/.codex");
        LocalQuota reader;
        const auto snap=reader.scan(home);
        QVERIFY(snap.time>0 && !snap.windows.isEmpty());
        qInfo() << "Local snapshot" << snap.planLabel() << QDateTime::fromMSecsSinceEpoch(snap.time);
        for (const auto &w:snap.windows)
            qInfo() << w.minutes << w.remaining(QDateTime::currentSecsSinceEpoch());
        QFrame card;
        card.setObjectName("card");
        card.resize(920,86);
        auto *layout=new QVBoxLayout(&card);
        layout->setContentsMargins(1,1,1,1);
        layout->addWidget(new QuotaBar);
        card.show();
        QTRY_COMPARE(card.findChild<QLabel*>("quotaPlan")->text(),snap.planLabel());
        shot(card,"local-usage");
        Task task;
        task.id=QFileInfo(dir).fileName();
        task.log=QDir::fromNativeSeparators(dir);
        task.state="completed";
        QFile stdoutLog(task.log+"/stdout.jsonl");
        QVERIFY(stdoutLog.open(QIODevice::ReadOnly));
        const auto start=QJsonDocument::fromJson(stdoutLog.readLine(4096)).object();
        QCOMPARE(start["type"].toString(),"thread.started");
        task.session=start["thread_id"].toString();
        QVERIFY(!task.sessionUrl().isEmpty());
        task.started=QFileInfo(stdoutLog).birthTime().toMSecsSinceEpoch();
        task.elapsed=QFileInfo(stdoutLog).lastModified().toMSecsSinceEpoch()-task.started+1000;
        const auto finalUsage=readTurnUsage(task,{});
        QVERIFY(finalUsage.complete());
        if (qEnvironmentVariableIsSet("MONITOR_VERIFY_RESUME_TOTAL")) {
            task.tool="codex_resume";
            task.reported=finalUsage;
            task.tokens=readTurnUsage(task,home);
            QVERIFY(task.tokens.complete());
            QCOMPARE(task.tokens.total,qEnvironmentVariable("MONITOR_VERIFY_RESUME_TOTAL").toLongLong());
            qInfo() << "CLI cumulative, resumed turn, uncached input" << finalUsage.total
                    << task.tokens.total << task.tokens.input-task.tokens.cached;
            return;
        }
        task.log.clear();
        const auto recorded=readTurnUsage(task,home);
        QVERIFY(recorded.complete());
        QCOMPARE(recorded.total,finalUsage.total);
        QCOMPARE(recorded.input,finalUsage.input);
        QCOMPARE(recorded.cached,finalUsage.cached);
        QCOMPARE(recorded.output,finalUsage.output);
        QCOMPARE(recorded.reasoning,finalUsage.reasoning);
        qInfo() << "Confirmed turn and stdout totals" << recorded.total;
    }

    void clientIdentity() {
        QCOMPARE(clientFromImage("C:\\Programs\\Antigravity\\resources\\bin\\language_server.exe"),"Antigravity");
        QCOMPARE(clientFromImage("D:/Apps/Windsurf/bin/language_server_windows_x64.exe"),"Windsurf");
        QCOMPARE(clientFromImage("D:/Apps/VS Code/Code.exe"),"VS Code");
        QVERIFY(clientFromImage("C:/bin/language_server.exe").isEmpty());
        QVERIFY(clientFromImage("C:/not-antigravity/language_server.exe").isEmpty());
        QVERIFY(clientFromImage("C:/Apps/Cursor/node.exe").isEmpty());
        QCOMPARE(cleanClientName("研发工具 2.1"),"研发工具 2.1");
        QVERIFY(cleanClientName("未知来源").isEmpty());
        QVERIFY(cleanClientName("全部来源").isEmpty());
        QVERIFY(cleanClientName("C:/token/path").isEmpty());
        QVERIFY(cleanClientName("Two\nLines").isEmpty());
        QVERIFY(cleanClientName(QString(33,'a')).isEmpty());

        Task a,b,c,d;
        a.started=QDateTime::currentMSecsSinceEpoch();
        a.clientName="Lab"; a.pid=1784; a.state="completed"; a.cwd="C:/A";
        a.tokens={120,90,10,8,130};
        b=a; b.clientName="LAB"; b.pid=5720; b.state="failed";
        c=a; c.clientName="Cursor"; c.pid=a.pid; c.cwd="C:/B"; c.state="cancelled";
        d=c; d.clientName.clear();
        const auto today=QDateTime::fromMSecsSinceEpoch(a.started).date();
        const auto stats=summarize({a,b,c,d},today,7,"lab");
        QCOMPARE(stats.count,2);
        QCOMPARE(stats.completed,1);
        QCOMPARE(stats.failed,1);
        QCOMPARE(stats.cancelled,0);
        QCOMPARE(stats.sums.total,260);
        QCOMPARE(stats.pairedInput,240);
        QCOMPARE(stats.uncached,60);
        QCOMPARE(stats.projects.size(),1);
        QCOMPARE(stats.models.first().count,2);
        QCOMPARE(stats.tools.first().count,2);
        QCOMPARE(stats.periods.last().total,260);
        QCOMPARE(summarize({a,b,c,d},today,7,"?").count,1);
    }

    void productionStdio() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Hub hub(dir.path());
        QCOMPARE(hub.start(), Hub::Started);
        QProcess node;
        // This handshake never starts a task. It should work on a build host
        // with Node installed but no Codex account or CLI.
        auto env = envFor(dir);
        env.insert("CODEX_BIN", QStandardPaths::findExecutable("node"));
        node.setProcessEnvironment(env);
        node.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        node.start("node", {"dist/index.js"});
        QVERIFY(node.waitForStarted());
        auto cleanup = qScopeGuard([&]{ node.closeWriteChannel(); node.waitForFinished(5000); });
        node.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"gemini-cli","version":"1"}}})" "\n");
        QTRY_COMPARE_WITH_TIMEOUT(hub.instances().size(),1,8000);
        QCOMPARE(hub.instances().first().pid, node.processId());
        QVERIFY(hub.tasks().isEmpty());
        QTRY_VERIFY(node.canReadLine());
        QVERIFY(QJsonDocument::fromJson(node.readLine()).object()["result"].isObject());
        node.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n");
        QTRY_COMPARE(hub.instances().first().clientName,"Gemini CLI");
        node.closeWriteChannel();
        QTRY_COMPARE(node.state(), QProcess::NotRunning);
        QCOMPARE(node.exitCode(),0);
        QTRY_VERIFY(hub.instances().isEmpty());
    }

    void disconnectWithFullHistory() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Hub hub(dir.path());
        QCOMPARE(hub.start(), Hub::Started);
        QFile address(dir.filePath("monitor.pipe"));
        QVERIFY(address.open(QIODevice::ReadOnly));
        QLocalSocket client;
        client.connectToServer(QString::fromLatin1(address.readAll()));
        address.close();
        QTRY_COMPARE(client.state(), QLocalSocket::ConnectedState);

        const auto uuid=[] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
        const QString running=uuid(), oldest=uuid();
        QJsonArray tasks{QJsonObject{{"task_id",running},{"status","running"},{"finishing",true}}};
        const QJsonObject stats{{"input_tokens",1},{"cached_input_tokens",0},
                                {"output_tokens",1},{"reasoning_output_tokens",0}};
        for (int i=0;i<50;++i)
            tasks.append(QJsonObject{{"task_id",i ? uuid() : oldest},{"status","completed"},{"stats",stats}});
        const QJsonObject msg{{"type","snapshot"},{"instance",uuid()},
                              {"pid",QCoreApplication::applicationPid()},{"tasks",tasks}};
        const auto line=QJsonDocument(msg).toJson(QJsonDocument::Compact)+'\n';
        QCOMPARE(client.write(line),line.size());
        QTRY_COMPARE(hub.tasks().size(),51);
        QCOMPARE(getTask(hub,running).state,"running");

        client.disconnectFromServer();
        QTRY_VERIFY(hub.instances().isEmpty());
        QCOMPARE(hub.tasks().size(),50);
        const auto offline=getTask(hub,running);
        QCOMPARE(offline.state,"offline");
        QVERIFY(!offline.finishing && !offline.canCancel());
        QVERIFY(getTask(hub,oldest).id.isEmpty());
    }

    void offlineLimits() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreHome=useTempHome(dir);
        const auto path=dir.filePath("console-limits.json");
        {
            Hub hub(dir.path());
            QCOMPARE(hub.start(),Hub::Started);
            Panel panel(hub);
            panel.restore();
            click(&panel,"nav-limits");
            auto *timeout=panel.findChild<QSpinBox*>("limit-timeout");
            auto *starts=panel.findChild<QSpinBox*>("limit-maxStarts");
            auto *save=panel.findChild<QAbstractButton*>("saveLimits");
            QVERIFY(timeout && starts && save);
            QVERIFY(hub.instances().isEmpty());
            QCOMPARE(timeout->value(),0);
            QCOMPARE(starts->value(),60);
            QVERIFY(!save->isEnabled());
            timeout->setFocus();
            timeout->selectAll();
            QTest::keyClicks(timeout,"1800");
            QCOMPARE(timeout->value(),1800);
            starts->setValue(24);
            click(&panel,"nav-all");
            click(&panel,"nav-limits");
            QCOMPARE(timeout->value(),1800);
            QCOMPARE(starts->value(),24);
            shot(panel,"console-offline");
            click(&panel,"saveLimits");
            const QJsonObject expected{{"timeout",1800},{"maxStarts",24}};
            const auto saved=QJsonDocument::fromJson(readFile(path)).object();
            QCOMPARE(saved.value("version").toInt(),1);
            QCOMPARE(saved.value("overrides").toObject(),expected);
        }
        // A fresh Hub and Panel must use the persisted overrides, even with no workers.
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        Panel panel(hub);
        panel.restore();
        click(&panel,"nav-limits");
        auto *timeout=panel.findChild<QSpinBox*>("limit-timeout");
        auto *starts=panel.findChild<QSpinBox*>("limit-maxStarts");
        auto *save=panel.findChild<QAbstractButton*>("saveLimits");
        QVERIFY(timeout && starts && save);
        QCOMPARE(timeout->value(),1800);
        QCOMPARE(starts->value(),24);
        const auto persisted=readFile(path);
        timeout->setValue(0);
        starts->setValue(32);
        click(&panel,"undoLimits");
        QCOMPARE(timeout->value(),1800);
        QCOMPARE(starts->value(),24);
        QVERIFY(!save->isEnabled());
        QCOMPARE(readFile(path),persisted);

        // Replace the file while the user has unsaved edits. Click immediately,
        // before a file watcher or refresh timer gets a chance to run.
        starts->setValue(12);
        QVERIFY(save->isEnabled());
        const QByteArray external=R"({"version":1,"overrides":{"maxConcurrency":2}})";
        QSaveFile replacement(path);
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        QCOMPARE(replacement.write(external),external.size());
        QVERIFY(replacement.commit());
        QTest::mouseClick(save,Qt::LeftButton);
        shot(panel,"console-conflict");
        QCOMPARE(readFile(path),external);
        QVERIFY(!save->isEnabled());
        QCOMPARE(starts->value(),12);
        click(&panel,"reloadLimits");
        auto *capacity=panel.findChild<QSpinBox*>("limit-maxConcurrency");
        QVERIFY(capacity);
        QCOMPARE(capacity->value(),2);
        QCOMPARE(timeout->value(),0);
        QCOMPARE(starts->value(),60);
        QVERIFY(!save->isEnabled());

        // With no draft, follow external changes while the page stays open.
        QSaveFile update(path);
        QVERIFY(update.open(QIODevice::WriteOnly));
        QCOMPARE(update.write(persisted),persisted.size());
        QVERIFY(update.commit());
        QTRY_COMPARE_WITH_TIMEOUT(starts->value(),24,3000);
        QCOMPARE(capacity->value(),3);
        QCOMPARE(timeout->value(),1800);
        QVERIFY(!save->isEnabled());
        QVERIFY(QFile::remove(path));
        QTRY_COMPARE_WITH_TIMEOUT(starts->value(),60,3000);
        QCOMPARE(timeout->value(),0);
        QVERIFY(!save->isEnabled());
        QVERIFY(!QFileInfo::exists(path));

        // Pinning "unlimited" must persist an explicit zero, unlike inheriting.
        click(&panel,"sourceLimit-timeout");
        QVERIFY(save->isEnabled());
        timeout->setFocus();
        QTest::keyClick(timeout,Qt::Key_S,Qt::ControlModifier);
        QTRY_VERIFY(QFileInfo::exists(path));
        const QJsonObject unlimited{{"timeout",0}};
        QCOMPARE(QJsonDocument::fromJson(readFile(path)).object().value("overrides").toObject(),unlimited);
    }

    void invalidLimits() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreHome=useTempHome(dir);
        const auto path=dir.filePath("console-limits.json");
        const QByteArray invalid=R"({"version":1,"overrides":)";
        append(path,invalid);
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        Panel panel(hub);
        panel.restore();
        click(&panel,"nav-limits");
        auto *capacity=panel.findChild<QSpinBox*>("limit-maxConcurrency");
        auto *save=panel.findChild<QAbstractButton*>("saveLimits");
        QVERIFY(capacity && save);
        capacity->setValue(2);
        shot(panel,"console-invalid");
        QVERIFY(!save->isEnabled());
        QCOMPARE(readFile(path),invalid);
    }

    void mixedLimits() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreHome=useTempHome(dir);
        const auto path=dir.filePath("console-limits.json");
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        Panel panel(hub);
        panel.restore();
        click(&panel,"nav-limits");
        const auto address=QString::fromLatin1(readFile(dir.filePath("monitor.pipe")));
        auto snapshot=[&](QLocalSocket &socket,int capacity,int busy,bool legacy) {
            socket.connectToServer(address);
            QTRY_COMPARE(socket.state(),QLocalSocket::ConnectedState);
            const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
            QJsonObject msg{{"type","snapshot"},{"instance",id},{"pid",QCoreApplication::applicationPid()},
                            {"max_concurrency",capacity},{"available_slots",qMax(0,capacity-busy)},
                            {"max_starts_per_hour",60},{"tasks",QJsonArray{}}};
            if (!legacy) {
                const QJsonObject base{{"maxConcurrency",capacity},{"maxStarts",60},{"timeout",0}};
                msg["limits"]=QJsonObject{{"base",base},{"overrides",QJsonObject{}}};
                msg["active_count"]=busy;
            }
            const auto line=QJsonDocument(msg).toJson(QJsonDocument::Compact)+'\n';
            QCOMPARE(socket.write(line),line.size());
            QTRY_VERIFY(hub.instances().contains(id));
            const auto instance=hub.instances().value(id);
            QCOMPARE(instance.capacity,capacity);
            QCOMPARE(instance.busy,busy);
            QCOMPARE(instance.limits.isEmpty(),legacy);
        };
        QLocalSocket first,second,legacy;
        snapshot(first,2,4,false); // A lower limit does not truncate the active count.
        snapshot(second,5,1,false);
        snapshot(legacy,2,1,true);
        QCOMPARE(hub.instances().size(),3);
        auto *capacity=panel.findChild<QSpinBox*>("limit-maxConcurrency");
        auto *starts=panel.findChild<QSpinBox*>("limit-maxStarts");
        auto *source=panel.findChild<QAbstractButton*>("sourceLimit-maxConcurrency");
        auto *slider=panel.findChild<QSlider*>("quickConcurrency");
        auto *save=panel.findChild<QAbstractButton*>("saveLimits");
        QVERIFY(capacity && starts && source && slider && save);
        QCOMPARE(capacity->text(),"各自");
        QVERIFY(!source->isEnabled());
        QCOMPARE(starts->value(),60);
        auto shows=[&](const QString &text) {
            for (const auto *label:panel.findChildren<QLabel*>())
                if (label->isVisible() && label->text().contains(text)) return true;
            return false;
        };
        QVERIFY(shows("1 个实例需重载"));
        QVERIFY(shows("运行中 6 个任务"));
        shot(panel,"console-mixed");
        // Enter on unchanged fields must not pin the inherited value or the mixed sentinel.
        for (auto *input:{capacity,starts}) {
            input->setFocus();
            QTest::keyClick(input,Qt::Key_Return);
            QVERIFY(!save->isEnabled());
        }
        QVERIFY(!QFileInfo::exists(path));
        QCOMPARE(capacity->text(),"各自");
        // The first tick also exercises selecting 1 when the mixed slider has no thumb.
        QTest::mouseClick(slider,Qt::LeftButton,Qt::NoModifier,QPoint(14,16));
        QCOMPARE(capacity->value(),1);
        QVERIFY(source->isEnabled());
        click(&panel,"saveLimits");
        const auto saved=readFile(path);
        const QJsonObject unified{{"maxConcurrency",1}};
        QCOMPARE(QJsonDocument::fromJson(saved).object().value("overrides").toObject(),unified);
        click(&panel,"sourceLimit-maxConcurrency");
        QCOMPARE(capacity->text(),"各自");
        QCOMPARE(readFile(path),saved);
        click(&panel,"undoLimits");
        QCOMPARE(capacity->value(),1);
        QVERIFY(!save->isEnabled());

        // The number field also accepts values beyond the quick slider's range.
        capacity->setFocus();
        capacity->selectAll();
        QTest::keyClicks(capacity,"16");
        QTest::keyClick(capacity,Qt::Key_Return);
        QCOMPARE(capacity->value(),16);
        starts->setValue(30);
        click(&panel,"sourceLimit-maxConcurrency");
        QCOMPARE(capacity->text(),"各自");
        QCOMPARE(starts->value(),30);
        click(&panel,"saveLimits");
        const QJsonObject remaining{{"maxStarts",30}};
        QCOMPARE(QJsonDocument::fromJson(readFile(path)).object().value("overrides").toObject(),remaining);
    }

    void persistentArchive() { testArchive(); }

    void usageMath() {
        const QDate day(2026,12,29);
        Task a;
        a.started=day.startOfDay().toMSecsSinceEpoch();
        a.state="completed"; a.tool="codex_resume"; a.cwd="C:/app";
        a.tokens={120,90,10,3,130};
        a.reported={900000,800000,999,90,900999};
        auto b=a;
        b.state="failed"; b.tokens={80,10,20,-1,100};
        b.cwd="C:/App"; b.tool="codex_exec";
        auto c=b;
        c.tokens={60,-1,-1,-1,-1};
        c.state="cancelled";
        auto running=a;
        running.state="running";
        auto prior=b;
        --prior.started;
        auto us=summarize({a,b,c,running,prior},day,1);
        QCOMPARE(us.count,3);
        QCOMPARE(us.known,2);
        QCOMPARE(us.projects.size(),1);
        QCOMPARE(us.tools.size(),2);
        QCOMPARE(us.projects.first().total,230);
        QCOMPARE(us.periods.first().total,230);
        QCOMPARE(us.sums.input,260);
        QCOMPARE(us.sums.output,30);
        QCOMPARE(us.pairedInput,200);
        QCOMPARE(us.sums.cached,100);
        QCOMPARE(us.uncached,100);
        QCOMPARE(us.sums.reasoning,3);
        QCOMPARE(summarize({prior},day,7).periods.at(5).total,100);
        QCOMPARE(summarize({c},day,30).sums.total,-1);
    }

    void archivePages() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreHome=useTempHome(dir);
        const auto now=QDateTime::currentMSecsSinceEpoch();
        const auto day=QDate::currentDate();
        const auto start=day.addDays(-6).startOfDay().toMSecsSinceEpoch();
        const auto file=dir.filePath("sessions/2026/10/01/rollout-example.jsonl");
        const auto uuid=[] {return QUuid::createUuid().toString(QUuid::WithoutBraces);};
        const QStringList names{"优化多实例任务调度与日志展示","为关卡编辑器补充撤销操作","检查场景资源依赖","验证移动端触摸事件",
            "导出材质预览图","实现角色移动系统","审查命名管道与任务取消逻辑"};
        const QStringList projects{"GameDemo","codex-cli-mcp","GodotTCP","Level Studio","Art Board"};
        const QStringList models{"gpt-6.3-astra","gpt-6.3","gpt-6.2","gpt-6.1"};
        for (int i=0;i<148;++i) {
            const auto time=start+(now-5000-start)*i/147;
            const auto event=[&](int minutes,double used,qint64 reset) {
                return QJsonObject{{"window_minutes",minutes},{"used_percent",used},{"resets_at",reset}};
            };
            const auto seconds=time/1000;
            const auto week=event(10080,4.+i*.36+(i/17)*1.4,now/1000+72000);
            const auto hour=event(300,(i%5)*7,(seconds/18000+1)*18000);
            QJsonObject rate{{"plan_type","plus"},{"limit_id","codex"},{"primary",hour},{"secondary",week}};
            QJsonObject p{{"type","token_count"},{"rate_limits",rate}};
            const auto stamp=QDateTime::fromMSecsSinceEpoch(time).toUTC().toString(Qt::ISODateWithMs);
            append(file,QJsonDocument(QJsonObject{{"timestamp",stamp},{"type","event_msg"},{"payload",p}}).toJson(QJsonDocument::Compact)+"\n");
        }
        QStringList ids;
        for (int i=0;i<38;++i) {
            const QString id=uuid();
            ids.append(id);
            const QString path=dir.filePath("logs/"+id+"/");
            const int input=(1+i%6)*(13300+(i*35113)%97775);
            const int output=1500+i*22;
            const auto usage=QJsonObject{{"input_tokens",input},{"cached_input_tokens",input*8/10},
                                         {"output_tokens",output},{"reasoning_output_tokens",output/3}};
            QJsonObject request{{"model",models[(i%10<5)?0:i%4]},{"effort",i%3?"medium":"high"}};
            const auto time=now-600000-i*(now-start-700000)/38;
            const auto data=QJsonObject{{"version",1},{"task_id",id},{"session_id",uuid()},
                {"pid",12860+i%4*7664},{"client_name",i%4<2?"Antigravity":i%4==2?"Claude Code":""},
                {"title",names.at(i%names.size())},{"cwd",dir.filePath(projects.at(i%10<4?0:i%5))},
                {"status",i%9==2?"failed":i%12==4?"cancelled":"completed"},
                {"tool",i%5?"codex_exec":"codex_review"},{"stats",usage},{"requested",request},
                {"started_at",time},{"elapsed_ms",26000+(i*43217)%320000}};
            append(path+"task.json",QJsonDocument(data).toJson(QJsonDocument::Compact));
            append(path+"stdout.jsonl","{}\n");
            append(path+".codex-cli-mcp","finished\n");
        }
        Hub hub(dir.path());
        QCOMPARE(hub.start(),Hub::Started);
        Panel panel(hub);
        panel.restore();
        click(&panel,"nav-history");
        auto *index=panel.findChild<HistoryArchive*>();
        QVERIFY(index);
        QTRY_COMPARE_WITH_TIMEOUT(index->tasks().size(),38,5000);
        auto *pages=panel.findChild<QLabel*>("historyPages");
        QVERIFY(pages);
        QCOMPARE(pages->text(),"1 / 4");
        shot(panel,"history");
        click(&panel,"historyNext");
        QCOMPARE(pages->text(),"2 / 4");
        click(&panel,"historyPrev");
        auto *search=panel.findChild<QLineEdit*>("historySearch");
        auto *filter=panel.findChild<QComboBox*>("historyStatus");
        auto *source=panel.findChild<QComboBox*>("historyClient");
        auto *count=panel.findChild<QLabel*>("historyCount");
        QVERIFY(search && filter && source && count);
        QCOMPARE(source->count(),4);
        source->setCurrentIndex(source->findText("未知来源"));
        QCOMPARE(count->text(),"9 / 38 条");
        source->setCurrentIndex(source->findText("Claude Code"));
        QCOMPARE(count->text(),"9 / 38 条");
        filter->setCurrentIndex(filter->findData("failed"));
        QCOMPARE(count->text(),"1 / 38 条");
        search->setText("PID 12860");
        QCOMPARE(count->text(),"0 / 38 条");
        click(&panel,"historyReset");
        QCOMPARE(source->currentIndex(),0);
        QCOMPARE(filter->currentIndex(),0);
        QVERIFY(search->text().isEmpty());
        source->setCurrentIndex(source->findText("Antigravity"));
        QCOMPARE(count->text(),"20 / 38 条");
        search->setText("PID 12860");
        QCOMPARE(count->text(),"10 / 38 条");
        search->setText(ids[0]);
        QTRY_COMPARE(pages->text(),"1 / 1");
        auto *row=panel.findChild<QWidget*>("historyRow-"+ids[0]);
        QVERIFY(row);
        click(row,"historySession");
        QCOMPARE(captured.toString(),"codex://threads/"+index->tasks().first().session);
        click(row,"historyLogs");
        auto *details=panel.findChild<Details*>();
        QVERIFY(details && details->isVisible());
        QVERIFY(details->findChild<QLabel*>("taskStats")->text().contains("Antigravity  ·  PID 12860"));
        details->close();
        search->clear();
        filter->setCurrentIndex(filter->findData("failed"));
        QTRY_COMPARE(pages->text(),"1 / 1");
        click(&panel,"historyReset");
        click(&panel,"nav-usage");
        auto *windows=panel.findChild<QComboBox*>("quotaWindow");
        auto *value=panel.findChild<QLabel*>("usageMetric-0");
        auto *byClient=panel.findChild<QComboBox*>("usageClient");
        QVERIFY(windows && value && byClient);
        QCOMPARE(value->text(),"38");
        QTRY_COMPARE(windows->count(),2);
        QCOMPARE(windows->currentData().toInt(),10080);
        shot(panel,"usage");
        const auto caption=panel.findChild<QLabel*>("usageQuotaCaption")->text();
        byClient->setCurrentIndex(byClient->findText("未知来源"));
        QCOMPARE(value->text(),"9");
        byClient->setCurrentIndex(byClient->findText("Antigravity"));
        QCOMPARE(value->text(),"20");
        QCOMPARE(windows->currentData().toInt(),10080);
        QCOMPARE(panel.findChild<QLabel*>("usageQuotaCaption")->text(),caption);
        shot(panel,"usage-client");
        windows->setCurrentIndex(windows->findData(300));
        click(&panel,"byTool");
        click(&panel,"usageDays-30");
        QCOMPARE(byClient->currentText(),"Antigravity");
        QCOMPARE(value->text(),"20");
        QCOMPARE(windows->currentData().toInt(),300);
        QVERIFY(panel.findChild<QLabel*>("usageQuotaCaption")->text().contains("每日快照范围"));
        shot(panel,"usage-month");
        click(&panel,"usageDays-1");
        QVERIFY(value->text().toInt()<38);
        panel.resize(panel.minimumSize());
        shot(panel,"usage-small");
        click(&panel,"nav-history");
        QCOMPARE(source->currentIndex(),0);
        shot(panel,"history-small");
        click(&panel,"nav-usage");
        QCOMPARE(byClient->currentText(),"Antigravity");
        click(&panel,"nav-all");
    }

    void multiInstancePanel() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restoreHome=useTempHome(dir);
        const auto local=dir.filePath("sessions/2026/10/01/rollout-sample.jsonl");
        const auto time=QDateTime::currentMSecsSinceEpoch()-10000;
        append(local,quotaEvent(time,"prolite",false));
        QProcess cli;
        cli.setProcessEnvironment(envFor(dir));
        cli.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        auto cleanup = qScopeGuard([&]{
            if (cli.state() != QProcess::NotRunning) {
                cli.closeWriteChannel();
                cli.waitForFinished(10000);
            }
        });
        Task target, other, done, failed;
        {
            Hub hub(dir.path());
            QCOMPARE(hub.start(), Hub::Started);
            Panel panel(hub);
            panel.restore();
            QVERIFY(panel.hasTray());
            auto *plan=panel.findChild<QLabel*>("quotaPlan");
            QVERIFY(plan);
            QTRY_COMPARE(plan->text(),"PRO LITE");
            QVERIFY(panel.findChild<QWidget*>("window10080"));
            QVERIFY(!panel.findChild<QWidget*>("window300"));
            shot(panel,"empty");
            append(local,quotaEvent(time+1000,"plus",true));
            panel.hide();
            panel.restore();
            QTRY_COMPARE(plan->text(),"PLUS");
            QVERIFY(panel.findChild<QWidget*>("window300")->isVisible());
            cli.start("node", {"test/monitor-fixture.mjs"});
            QVERIFY(cli.waitForStarted());
            QTRY_COMPARE_WITH_TIMEOUT(hub.instances().size(),2,12000);
            QTRY_VERIFY_WITH_TIMEOUT(cli.canReadLine(),15000);
            QCOMPARE(cli.readLine().trimmed(),QByteArray("ready"));
            QTRY_COMPARE_WITH_TIMEOUT(hub.tasks().size(),6,10000);
            auto ready = [&] {
                for(const auto &t: hub.tasks())
                    if(t.session.isEmpty() || (t.state=="running" && t.events<5) ||
                       (!t.ephemeral && !t.settings.observed)) return false;
                return true;
            };
            QTRY_VERIFY_WITH_TIMEOUT(ready(),6000);
            QTRY_VERIFY_WITH_TIMEOUT(hub.tasks().first().elapsed>=1000,2500);
            for (const auto &t : hub.tasks()) {
                QVERIFY(!t.title.contains("[hold]"));
                if(t.canCancel()) { if(t.ephemeral) other=t; else target=t; }
                if(t.state=="completed" && !t.ephemeral) done=t;
                if(t.state=="failed") failed=t;
            }
            QVERIFY(!target.id.isEmpty() && !done.id.isEmpty() && !failed.id.isEmpty() && !other.id.isEmpty());
            QVERIFY(other.pid!=target.pid);
            QCOMPARE(target.clientName,"Antigravity");
            QCOMPARE(done.clientName,"Antigravity");
            QCOMPARE(other.clientName,"Claude Code");
            QCOMPARE(failed.clientName,"Claude Code");
            for (const auto &task : {target,other}) {
                const auto pid=QString::number(task.pid);
                auto *nav=panel.findChild<QAbstractButton*>("source-"+pid);
                QVERIFY(nav);
                QCOMPARE(nav->text(),task.clientName+"\nPID "+pid);
                QCOMPARE(hub.instances().value(task.instance).clientName,task.clientName);
            }
            QCOMPARE(target.tokens.total,193351);
            QCOMPARE(other.tokens.total,-1);
            QCOMPARE(done.tokens.total,25323);
            QCOMPARE(done.tool,"codex_resume");
            QCOMPARE(done.reported.total,3312673);
            QCOMPARE(target.settings.model,"gpt-6.3-astra");
            QCOMPARE(target.settings.effort,"low");
            QCOMPARE(target.settings.accessText(),"只读");
            QVERIFY(!other.settings.observed);
            QCOMPARE(other.settings.effort,"high");
            QCOMPARE(other.settings.sandbox,"workspace-write");
            shot(panel,"main");
            auto bothAt=[&](int limit) {
                if(hub.instances().size()!=2) return false;
                for(const auto &instance:hub.instances())
                    if(instance.capacity!=limit || instance.busy!=1) return false;
                return true;
            };
            QTRY_VERIFY(bothAt(3));
            const auto fullSize=panel.size();
            click(&panel,"nav-limits");
            auto *capacity=panel.findChild<QSpinBox*>("limit-maxConcurrency");
            QVERIFY(capacity && capacity->isVisible());
            QCOMPARE(capacity->value(),3);
            shot(panel,"console");
            panel.resize(panel.minimumSize());
            shot(panel,"console-small");
            panel.resize(fullSize);
            capacity->setValue(1);
            shot(panel,"console-edited");
            QVERIFY(bothAt(3));
            click(&panel,"saveLimits");
            QTRY_VERIFY_WITH_TIMEOUT(bothAt(1),8000);
            QVERIFY(getTask(hub,target.id).canCancel() && getTask(hub,other.id).canCancel());
            shot(panel,"console-applied");
            click(&panel,"nav-all");
            panel.close();
            panel.restore();
            click(&panel,"nav-limits");
            capacity=panel.findChild<QSpinBox*>("limit-maxConcurrency");
            QVERIFY(capacity);
            QCOMPARE(capacity->value(),1);
            const auto path=dir.filePath("console-limits.json");
            const auto saved=readFile(path);
            const QJsonObject expected{{"maxConcurrency",1}};
            QCOMPARE(QJsonDocument::fromJson(saved).object().value("overrides").toObject(),expected);
            click(&panel,"inheritLimits");
            QCOMPARE(readFile(path),saved);
            QVERIFY(bothAt(1));
            click(&panel,"saveLimits");
            QTRY_VERIFY_WITH_TIMEOUT(bothAt(3),8000);
            QVERIFY(getTask(hub,target.id).canCancel() && getTask(hub,other.id).canCancel());
            click(&panel,"nav-all");
            auto row = [&](const Task &t) {return panel.findChild<QWidget*>("row-"+t.id);};
            QVERIFY(row(target) && row(other));
            QCOMPARE(row(target)->findChild<QLabel*>("tokenTotal")->text(),"193,351");
            QCOMPARE(row(other)->findChild<QLabel*>("tokenTotal")->text(),"—");
            QVERIFY(!row(other)->findChild<QAbstractButton*>("openSession")->isEnabled());
            click(row(target),"openSession");
            QCOMPARE(captured.toString(),"codex://threads/"+target.session);
            click(row(target),"viewLogs");
            auto *dialog = panel.findChild<Details*>();
            QVERIFY(dialog && dialog->isVisible());
            QCOMPARE(dialog->findChild<QLabel*>("model")->text(),"gpt-6.3-astra");
            QCOMPARE(dialog->findChild<QLabel*>("effort")->text(),"low");
            QCOMPARE(dialog->findChild<QLabel*>("access")->text(),"只读");
            QCOMPARE(dialog->findChild<QLabel*>("network")->text(),"受限");
            QCOMPARE(dialog->findChild<QLabel*>("approval")->text(),"按需申请");
            QCOMPARE(dialog->findChild<QLabel*>("tokenInput")->text(),"188,518");
            QCOMPARE(dialog->findChild<QLabel*>("tokenCached")->text(),"170,375");
            QCOMPARE(dialog->findChild<QLabel*>("tokenUncached")->text(),"18,143");
            QCOMPARE(dialog->findChild<QLabel*>("tokenReasoning")->text(),"9");
            QCOMPARE(dialog->findChild<QLabel*>("tokenOutput")->text(),"4,833");
            QCOMPARE(dialog->findChild<QLabel*>("tokenTotal")->text(),"193,351");
            shot(*dialog,"details");
            auto *text = dialog->findChild<QPlainTextEdit*>("logText");
            QVERIFY(text && text->toPlainText().contains("git status"));
            click(dialog,"tab2");
            QVERIFY(text->toPlainText().contains("thread.started"));
            click(dialog,"logFolder");
            QCOMPARE(captured.toLocalFile(),target.log);
            dialog->close();
            QTest::qWait(40);
            click(row(done),"viewLogs");
            dialog=panel.findChild<Details*>();
            QVERIFY(dialog);
            QCOMPARE(dialog->findChild<QLabel*>("tokenTotal")->text(),"25,323");
            click(dialog,"tab1");
            QVERIFY(dialog->findChild<QPlainTextEdit*>("logText")->toPlainText().contains("已完成检查"));
            dialog->close();
            QTest::qWait(40);
            click(row(failed),"viewLogs");
            dialog=panel.findChild<Details*>();
            QVERIFY(dialog);
            click(dialog,"tab3");
            QVERIFY(dialog->findChild<QPlainTextEdit*>("logText")->toPlainText().contains("Fixture diagnostic"));
            dialog->close();
            QTest::qWait(40);

            click(&panel,"nav-running");
            QVERIFY(row(target) && row(other) && !row(done));
            auto *search=panel.findChild<QLineEdit*>("search");
            QVERIFY(search);
            search->setText("只读");
            QTest::qWait(50);
            QVERIFY(row(target) && !row(other));
            search->setText("GodotTCP");
            QTest::qWait(50);
            QVERIFY(!row(target) && row(other));
            search->setText("antigravity");
            QTest::qWait(50);
            QVERIFY(row(target) && !row(other));
            search->clear();
            click(&panel,"source-"+QString::number(target.pid));
            QVERIFY(row(target) && !row(other));
            click(&panel,"nav-all");
            QVERIFY(row(done) && !row(failed));
            click(&panel,"source-all");
            QVERIFY(row(failed));
            panel.resize(panel.minimumSize());
            shot(panel,"small");
            panel.close();
            QVERIFY(!panel.isVisible() && panel.hasTray());
            panel.findChild<QAction*>("showPanel")->trigger();
            QVERIFY(panel.isVisible());
            panel.close();
            QProcess second;
            second.setProcessEnvironment(envFor(dir));
            second.start(bin+"/CodexCliMcpConsole.exe",{"--settings"});
            QVERIFY(second.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(panel.isVisible(),6000);
            QTRY_VERIFY_WITH_TIMEOUT(capacity->isVisible(),3000);
            QTRY_COMPARE(second.state(), QProcess::NotRunning);
            QCOMPARE(second.exitCode(),0);
        }
        // Restart only the GUI. Both jobs must still be running and reappear.
        Hub hub(dir.path());
        QCOMPARE(hub.start(), Hub::Started);
        Panel panel(hub);
        panel.restore();
        QTRY_COMPARE_WITH_TIMEOUT(hub.instances().size(),2,10000);
        QTRY_COMPARE_WITH_TIMEOUT(hub.tasks().size(),6,5000);
        QVERIFY(getTask(hub,other.id).canCancel() && getTask(hub,target.id).canCancel());
        QCOMPARE(getTask(hub,target.id).clientName,"Antigravity");
        QCOMPARE(getTask(hub,other.id).clientName,"Claude Code");
        auto *row=panel.findChild<QWidget*>("row-"+target.id);
        QVERIFY(row);
        QTRY_VERIFY(row->isVisible());
        QTimer::singleShot(120,&panel,[]{
            if(auto *box=qobject_cast<QDialog*>(QApplication::activeModalWidget())) box->reject();
        });
        click(row,"cancelTask");
        QVERIFY(getTask(hub,target.id).canCancel());
        bool confirmed=false;
        QTimer::singleShot(180,&panel,[&]{
            auto *box=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!box) return;
            auto *yes=box->findChild<QPushButton*>("confirmStop");
            if (!yes) {box->reject(); return;}
            confirmed=true;
            box->grab().save(bin+"/confirm.png");
            QTest::mouseClick(yes,Qt::LeftButton);
        });
        click(row,"cancelTask");
        QVERIFY(confirmed);
        QTRY_COMPARE_WITH_TIMEOUT(getTask(hub,target.id).state,"cancelled",10000);
        QVERIFY(!hub.cancel(target));
        QVERIFY(getTask(hub,other.id).canCancel());
        cli.closeWriteChannel();
        QTRY_COMPARE_WITH_TIMEOUT(cli.state(),QProcess::NotRunning,12000);
        QCOMPARE(cli.exitCode(),0);
        QVERIFY(cli.readAll().contains("PASS targeted cancellation and process tree exit"));
        QTRY_VERIFY(hub.instances().isEmpty());
        QVERIFY(!hub.cancel(other));
        QCOMPARE(hub.tasks().size(),6);
    }

    void cleanupTestCase() {
        QDesktopServices::unsetUrlHandler("codex");
        QDesktopServices::unsetUrlHandler("file");
        // Optional interactive check with a known, persisted local conversation.
        if (qEnvironmentVariableIsSet("MONITOR_TEST_SESSION")) {
            Task t;
            t.session = qEnvironmentVariable("MONITOR_TEST_SESSION");
            QVERIFY(t.sessionUrl().isValid());
            QVERIFY(QDesktopServices::openUrl(t.sessionUrl()));
        }
    }
};
QTEST_MAIN(MonitorTest)
#include "tests.moc"
