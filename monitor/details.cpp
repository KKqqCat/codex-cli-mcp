#include "details.h"
#include "art.h"

namespace {
constexpr qint64 Tail = 192 * 1024;
const QStringList files{"stdout.jsonl","final.txt","stdout.jsonl","stderr.log"};

QString activity(const QByteArray &data) {
    QStringList rows;
    for (const auto &line : data.split('\n')) {
        const auto event=QJsonDocument::fromJson(line).object();
        const auto type=event["type"].toString();
        if (type=="thread.started") rows << "◆  会话已建立";
        if (type=="turn.started") rows << "›  开始执行";
        if (type=="turn.completed") rows << "✓  执行完成";
        if (type=="turn.failed" || type=="error") {
            rows << "×  "+event["error"].toObject()["message"].toString(event["message"].toString("执行失败"));
        }
        if (type!="item.started" && type!="item.completed") continue;
        const auto item=event["item"].toObject();
        const auto kind=item["type"].toString();
        if (kind=="command_execution") {
            if (type=="item.started") rows << "$  "+item["command"].toString();
            else {
                auto result=item["aggregated_output"].toString().trimmed();
                if (!result.isEmpty()) rows << result.left(1800)+(result.size()>1800?" …":"");
                rows << "   退出码  "+QString::number(item["exit_code"].toInt());
            }
        } else if (type=="item.completed") {
            if (kind=="agent_message") rows << item["text"].toString();
            else if (kind=="file_change") {
                auto changes=item["changes"].toArray();
                for(const auto &c : changes) rows << "▸  "+c.toObject()["path"].toString();
            } else if (kind=="mcp_tool_call") {
                rows << "◇  "+item["server"].toString()+" / "+item["tool"].toString();
            } else if (kind!="tool_call" && !kind.isEmpty()) rows << "·  "+kind;
        }
    }
    return rows.join("\n\n");
}

QWidget *idRow(const QString &label, const QString &value) {
    auto *row=new QWidget;
    auto *line=new QHBoxLayout(row);
    line->setContentsMargins(0,0,0,0);
    auto *field=Art::label(label,12,"#698093");
    field->setFixedWidth(58);
    line->addWidget(field);
    auto *id=Art::label(value,12,"#40596e");
    id->setFont(Art::font(12,QFont::Normal,true));
    id->setTextInteractionFlags(Qt::TextSelectableByMouse);
    line->addWidget(id);
    line->addStretch();
    return row;
}
}

Details::Details(Task task, Hub &hub, QWidget *parent) : QDialog(parent), current(task) {
    setWindowTitle("任务日志 · Codex CLI MCP Console");
    setObjectName("details");
    resize(862,qMin(750,screen()->availableGeometry().height()-50));
    setMinimumSize(710,490);
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    auto *layout=new QVBoxLayout(this);
    layout->setSpacing(11); layout->setContentsMargins(24,21,24,18);
    auto *heading=new QHBoxLayout;
    auto *title=Art::label("",18,"#1b3044",QFont::DemiBold);
    title->setText(title->fontMetrics().elidedText(task.title,Qt::ElideRight,425));
    title->setToolTip(Qt::convertFromPlainText(task.title));
    heading->addWidget(title);
    heading->addStretch();
    open=Art::button("打开会话","open","#087765","session");
    stop=Art::button("取消任务","stop","#cf444e","danger");
    connect(open,&QPushButton::clicked,this,[this] { emit jump(current); });
    connect(stop,&QPushButton::clicked,this,[this] { emit cancel(current); });
    heading->addWidget(open);
    heading->addWidget(stop);
    layout->addLayout(heading);
    stats=Art::label("",13,"#536e84");
    stats->setObjectName("taskStats");
    stats->setWordWrap(true);
    layout->addWidget(stats);
    project=Art::label("",12,"#647b90");
    project->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(project);
    auto *strip=new QFrame;
    strip->setObjectName("card");
    auto *summary=new QVBoxLayout(strip);
    summary->setContentsMargins(15,10,15,10);
    summary->setSpacing(9);
    auto *values=new QHBoxLayout;
    summary->addLayout(values);
    values->setSpacing(14);
    const QStringList labels{"模型","Effort","访问权限","网络","审批"};
    const QStringList keys{"model","effort","access","network","approval"};
    for (int i=0;i<labels.size();++i) {
        auto *column=new QVBoxLayout;
        column->setSpacing(3);
        column->addWidget(Art::label(labels[i],12,"#667e90"));
        auto *value=Art::label("",13,i==2?"#087765":"#1b394d",QFont::DemiBold);
        value->setObjectName(keys[i]);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        fields.append(value);
        column->addWidget(value);
        values->addLayout(column,i==0?18:i==2||i==4?12:9);
    }
    origin=Art::label("",12,"#537084");
    values->addWidget(origin);
    auto *rule=new QFrame;
    rule->setFixedHeight(1);
    rule->setStyleSheet("background:#e7edf2;");
    summary->addWidget(rule);
    const QStringList tokenLabels{"本轮 Token","输入","其中缓存命中","未缓存输入","输出","其中推理"};
    const QStringList ids{"tokenTotal","tokenInput","tokenCached","tokenUncached","tokenOutput","tokenReasoning"};
    auto *usage=new QHBoxLayout;
    usage->setSpacing(10);
    for (int i=0;i<ids.size();++i) {
        auto *column=new QVBoxLayout;
        column->setSpacing(3);
        column->addWidget(Art::label(tokenLabels[i],12,"#667e90"));
        auto *v=Art::label("",14,i==0?"#087765":i==1||i==4?"#1b394d":"#5d7182",QFont::DemiBold);
        v->setObjectName(ids[i]);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        tokenFields.append(v);
        column->addWidget(v);
        usage->addLayout(column,1);
    }
    summary->addLayout(usage);
    layout->addWidget(strip);
    auto *tabs=new QHBoxLayout;
    tabs->setSpacing(6);
    const QStringList names{"执行动态","最终答复","原始 JSONL","错误输出"};
    for(int i=0;i<names.size();++i) {
        auto *btn=Art::button(names[i],"","");
        btn->setCheckable(true);
        btn->setObjectName("tab"+QString::number(i));
        buttons.append(btn);
        connect(btn,&QPushButton::clicked,this,[this,i]{switchTab(i);});
        tabs->addWidget(btn);
    }
    tabs->addStretch();
    follow=Art::button("跟随末尾","follow","#087765");
    follow->setCheckable(true);
    follow->setChecked(true);
    tabs->addWidget(follow);
    layout->addLayout(tabs);
    text=new QPlainTextEdit;
    text->setReadOnly(true);
    text->setObjectName("logText");
    text->setFont(Art::font(13,QFont::Normal,true));
    text->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    text->setStyleSheet("background:#142333;color:#e2edf6;border:0;border-radius:11px;padding:13px;selection-background-color:#22796f;");
    connect(follow,&QPushButton::toggled,this,[this](bool checked) {
        if(checked) text->verticalScrollBar()->setValue(text->verticalScrollBar()->maximum());
    });
    layout->addWidget(text,1);
    auto *tools=new QHBoxLayout;
    hint=Art::label("",12,"#627b90");
    hint->setObjectName("logHint");
    tools->addWidget(hint);
    tools->addStretch();
    auto *copy=Art::button("复制内容","copy","#54718a");
    connect(copy,&QPushButton::clicked,this,[this,copy]{
        QApplication::clipboard()->setText(text->toPlainText());
        copy->setText("已复制");
        QTimer::singleShot(1200,copy,[copy]{copy->setText("复制内容");});
    });
    tools->addWidget(copy);
    auto *folder=Art::button("日志目录","folder","#54718a");
    folder->setObjectName("logFolder");
    connect(folder,&QPushButton::clicked,this,[this]{
        if(!validDirectory() || !QDesktopServices::openUrl(QUrl::fromLocalFile(current.log)))
            hint->setText("日志目录不可用或已清理");
    });
    tools->addWidget(folder);
    layout->addLayout(tools);
    layout->addWidget(idRow("任务 ID",current.id));
    auto *session=idRow("会话 ID","");
    source=session->findChildren<QLabel*>().last();
    layout->addWidget(session);
    connect(&hub,&Hub::changed,this,[this,&hub]{
        const auto all=hub.tasks();
        for (const auto &t: all) if (t.id==current.id) {
            current=t;
            updateHeader();
            refresh();
            return;
        }
        stop->setEnabled(false);
    });
    connect(&update,&QTimer::timeout,this,&Details::refresh);
    updateHeader();
    switchTab(0);
}

void Details::updateHeader() {
    const auto &u=current.tokens;
    const auto uncached=u.cached>=0 && u.input>=u.cached ? u.input-u.cached : -1;
    const qint64 counts[]{u.total,u.input,u.cached,uncached,u.output,u.reasoning};
    const QString hintText=QString("本轮包含多次模型调用时，输入会累计。缓存命中已包含在输入中，推理已包含在输出中。\n")+
        (current.inheritsHistory() && u.total<0 ? "未匹配到本轮记录，已排除会话累计值。" : "— 表示未报告。")+
        (current.state=="completed"?"":"当前仅显示已记录的用量。");
    for (int i=0;i<tokenFields.size();++i) {
        tokenFields[i]->setText(Art::tokens(counts[i]));
        tokenFields[i]->setToolTip(hintText);
    }
    const auto &s=current.settings;
    const QStringList texts{s.model,s.effort,s.accessText(),s.networkText(),s.approvalText()};
    for (int i=0;i<texts.size();++i) {
        fields[i]->setText(texts[i].isEmpty() ? "未报告" : texts[i]);
        fields[i]->setToolTip(Qt::convertFromPlainText(s.description()));
    }
    origin->setText(s.observed ? "会话记录" : "启动参数");
    origin->setStyleSheet(s.observed ? "color:#087765;background:#e0f6ef;border-radius:6px;padding:5px 8px;"
                                     : "color:#8b641c;background:#fff3d7;border-radius:6px;padding:5px 8px;");
    origin->setToolTip(s.observed ? "来自本轮会话的实际设置" : "仅显示传给 CLI 的参数，实际设置尚未确认");
    const auto dir=QDir::toNativeSeparators(current.worktree.isEmpty()?
        (current.cwd.isEmpty()?current.project():current.cwd):current.worktree);
    project->setText(project->fontMetrics().elidedText(dir,Qt::ElideMiddle,640));
    project->setToolTip(Qt::convertFromPlainText(dir));
    const QString state = current.state=="completed" ? "已完成" : current.state=="failed" ? "失败"
        : current.state=="cancelled" ? "已取消" : current.state=="offline" ? "结果未知"
        : current.stopping ? "取消中" : current.finishing ? "收尾中" : "运行中";
    stats->setText(QString("%1   ·   %2   ·   %3   ·   %4   ·   %5 条命令   ·   %6 个事件")
        .arg(state+"   ·   "+current.toolName(),clientLabel(current.clientName,current.pid))
        .arg(QDateTime::fromMSecsSinceEpoch(current.started).toString("MM/dd HH:mm:ss"),current.duration())
        .arg(current.commands).arg(current.events)+(current.error.isEmpty()?"":"   ·   "+current.error));
    source->setText(current.session.isEmpty()?"—":current.session+(current.ephemeral?"  (临时)":""));
    stop->setVisible(current.state=="running");
    stop->setEnabled(current.canCancel());
    open->setEnabled(!current.sessionUrl().isEmpty());
    if(current.state=="running" && !update.isActive()) update.start(1200);
    if(current.state!="running") update.stop();
}

bool Details::validDirectory() const {
    const QFileInfo dir(current.log);
    return isLocalPath(current.log) &&
        dir.isDir() && !dir.isSymLink() && !dir.isJunction() && dir.fileName()==current.id;
}

void Details::switchTab(int index) {
    tab=index;
    for(int i=0;i<buttons.size();++i) buttons[i]->setChecked(i==tab);
    previous.clear();
    text->clear();
    refresh();
}

void Details::refresh() {
    const QString file=files[tab];
    QFile input(current.log+"/"+file);
    if(!validDirectory() || !isLocalPath(input.fileName()) || !input.open(QIODevice::ReadOnly)) {
        hint->setText("暂无可读文件");
        text->setPlainText(tab==1 && current.state=="running" ? "任务结束后会显示最终答复。" :
            tab==1 ? "没有生成最终答复文件，请查看执行动态。" : "正在等待日志，或日志已被清理。");
        previous.clear();
        return;
    }
    auto offset=qMax<qint64>(0,input.size()-Tail);
    input.seek(offset);
    auto data=input.read(Tail);
    if (offset && tab==0) {
        const auto newline=data.indexOf('\n');
        if(newline>=0) data.remove(0,newline+1);
    }
    hint->setText(file + (offset ? "  ·  仅显示最后 192 KiB" : "") + (current.state=="running"?"  ·  实时":""));
    if(!previous.isNull() && data==previous && !text->document()->isEmpty()) return;
    previous=data;
    auto display=tab==0 ? activity(data) : QString::fromUtf8(data);
    if(display.isEmpty()) display=tab==3 ? "暂无错误输出。" : "暂无可显示的内容。";
    auto *scroll=text->verticalScrollBar();
    const int old=scroll->value();
    text->setPlainText(display);
    scroll->setValue(follow->isChecked() && tab!=1 ? scroll->maximum() : old);
}
