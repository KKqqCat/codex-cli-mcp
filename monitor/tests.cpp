#include <QtTest>
#include "panel.h"
#include "details.h"
#include "art.h"
#include "quota.h"

class MonitorTest final : public QObject {
    Q_OBJECT
    QUrl captured;
    const QString bin = QCoreApplication::applicationDirPath();

    static QProcessEnvironment envFor(const QTemporaryDir &dir) {
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("CODEX_MONITOR_DIR", dir.path());
        env.insert("CODEX_LOG_DIR", dir.filePath("logs"));
        env.remove("CODEX_CLI_MCP_CHILD");
        return env;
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
        node.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})" "\n");
        QTRY_COMPARE_WITH_TIMEOUT(hub.instances().size(),1,8000);
        QCOMPARE(hub.instances().first().pid, node.processId());
        QVERIFY(hub.tasks().isEmpty());
        QTRY_VERIFY(node.canReadLine());
        QVERIFY(QJsonDocument::fromJson(node.readLine()).object()["result"].isObject());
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

    void multiInstancePanel() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto home=qgetenv("CODEX_HOME");
        qputenv("CODEX_HOME",dir.path().toUtf8());
        auto restoreHome=qScopeGuard([&]{
            if(home.isNull()) qunsetenv("CODEX_HOME"); else qputenv("CODEX_HOME",home);
        });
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
            second.start(bin+"/CodexMonitor.exe",{"--tray"});
            QVERIFY(second.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(panel.isVisible(),6000);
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
