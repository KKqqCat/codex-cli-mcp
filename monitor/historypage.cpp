#include "historypage.h"
#include "art.h"
#include "clientfilter.h"
#include "rangebuttons.h"

namespace {
constexpr int pageSize=10;
constexpr int timeWidth=95, stateWidth=85, durationWidth=87, tokensWidth=105, actionsWidth=145;

bool hasLogs(const Task &task) {
    if (task.log.isEmpty() || task.id.isEmpty() || !isLocalPath(task.log)) return false;
    const QFileInfo dir(task.log);
    if (dir.fileName()!=task.id || dir.isSymLink() || dir.isJunction() || !dir.isDir()) return false;
    for (const auto &name : {"stdout.jsonl","final.txt","stderr.log"}) {
        const QFileInfo f(QDir(task.log),name);
        if (isLocalPath(f.filePath()) && f.isFile() && f.isReadable()) return true;
    }
    return false;
}

QString titleFor(const Task &task) {
    const auto title=task.title.simplified();
    return title.isEmpty() ? "任务 "+task.id.left(8) : title;
}

QString toolFor(const Task &task) {
    return task.tool.isEmpty() ? QString() : task.toolName();
}

QString tokenTip(const TokenUsage &usage) {
    if (usage.total<0) return "暂无可核对的本轮 Token 记录";
    return QString("本轮 Token  %1\n输入  %2    其中缓存  %3\n输出  %4    其中推理  %5")
        .arg(Art::tokens(usage.total),Art::tokens(usage.input),Art::tokens(usage.cached),
             Art::tokens(usage.output),Art::tokens(usage.reasoning));
}

// A fixed number of cells is reused as filters, page and archive contents change.
class Summary final : public QAbstractButton {
public:
    QString title, project, model, tool;
    Summary() { setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding); }
    void bind(const Task &task, bool actionable) {
        title=titleFor(task);
        tool=task.tool;
        project=task.project();
        if (!tool.isEmpty()) project+="  ·  "+toolFor(task);
        project=clientLabel(task.clientName,task.pid)+"  ·  "+project;
        model=task.settings.model.isEmpty() ? QString("模型未记录") : task.settings.model;
        if (!task.settings.effort.isEmpty()) model+="  ·  "+task.settings.effort;
        setAccessibleName(title);
        setAccessibleDescription(project+"  "+model);
        QStringList tip{title,clientLabel(task.clientName,task.pid)};
        if (!task.cwd.isEmpty()) tip<<QDir::toNativeSeparators(task.cwd);
        tip<<task.settings.description()<<"任务 ID  "+task.id;
        if (!task.session.isEmpty()) tip<<"会话 ID  "+task.session;
        setToolTip(Qt::convertFromPlainText(tip.join('\n')));
        setEnabled(actionable);
        setCursor(actionable ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const int center=height()/2;
        const int x=width()>=300 ? 46 : 0;
        if (x) {
            const QString glyph=tool=="codex_resume" ? "resume" : tool=="codex_fork" ? "fork" :
                tool=="codex_review" ? "review" : tool=="codex_exec" ? "terminal" : "logs";
            const auto bg=glyph=="resume" ? "#e3f6f2" : glyph=="review" ? "#f2eefc" :
                glyph=="fork" ? "#fff2d9" : "#edf3fb";
            const auto ink=glyph=="resume" ? "#0a8373" : glyph=="review" ? "#795ec5" :
                glyph=="fork" ? "#ac751f" : "#486fba";
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(bg));
            p.drawRoundedRect(QRectF(0,center-17,34,34),10,10);
            Art::icon(glyph,ink,18).paint(&p,8,center-9,18,18);
        }
        auto text=[&](const QString &s,int y,const QFont &font,QColor color) {
            const int available=qMax(0,width()-x-10);
            p.setFont(font);
            p.setPen(color);
            p.drawText(QRect(x,y,available,20),Qt::AlignLeft|Qt::AlignVCenter|Qt::TextSingleLine,
                       p.fontMetrics().elidedText(s,Qt::ElideRight,available));
        };
        text(title,center-30,Art::font(14,QFont::Bold),
            QColor(isEnabled() && (underMouse() || hasFocus()) ? "#087c6d" : "#1b3248"));
        text(project,center-9,Art::font(13),QColor("#4d647a"));
        text(model,center+10,Art::font(12),QColor("#527485"));
    }
};

QFrame *divider() {
    auto *line = new QFrame;
    line->setFixedHeight(1);
    line->setStyleSheet("background:#e5ecf2;");
    return line;
}
} // namespace

struct HistoryPage::Row final : QWidget {
    Task task;
    QLabel *date, *clock, *result, *duration, *tokens;
    Summary *summary;
    QPushButton *session, *logs;
    explicit Row(HistoryPage *owner) {
        setFixedHeight(80);
        setAttribute(Qt::WA_Hover);
        auto *line = new QHBoxLayout(this);
        line->setContentsMargins(18,0,10,0);
        line->setSpacing(0);
        auto *when = new QWidget;
        when->setFixedWidth(timeWidth);
        auto *stack = new QVBoxLayout(when);
        stack->setContentsMargins(0,0,0,0);
        stack->setSpacing(3);
        date=Art::label("",13,"#263f57",QFont::DemiBold);
        clock=Art::label("",12,"#617890");
        stack->addStretch();
        stack->addWidget(date);
        stack->addWidget(clock);
        stack->addStretch();
        line->addWidget(when);
        summary=new Summary;
        line->addWidget(summary,1);
        result=Art::label("",12,"#5f7589",QFont::Medium);
        result->setFixedSize(69,26);
        result->setAlignment(Qt::AlignCenter);
        line->addWidget(result);
        line->addSpacing(stateWidth-result->width());
        duration=Art::label("",13,"#425c72");
        duration->setFixedWidth(durationWidth);
        line->addWidget(duration);
        tokens=Art::label("",13,"#26475d",QFont::DemiBold);
        tokens->setObjectName("historyTokens");
        tokens->setFixedWidth(tokensWidth);
        line->addWidget(tokens);
        session=Art::button("会话","open","#087765","session");
        session->setObjectName("historySession");
        session->setFixedWidth(77);
        logs=Art::button("日志","logs","#4a647d","plain");
        logs->setObjectName("historyLogs");
        logs->setFixedWidth(actionsWidth-session->width()-3);
        line->addWidget(session);
        line->addSpacing(3);
        line->addWidget(logs);
        connect(session,&QPushButton::clicked,owner,[this,owner]{emit owner->openSession(task);});
        connect(logs,&QPushButton::clicked,owner,[this,owner]{
            if (hasLogs(task)) emit owner->logs(task);
            else updateActions();
        });
        connect(summary,&QAbstractButton::clicked,owner,[this]{
            if (session->isEnabled()) session->click();
            else logs->click();
        });
    }
    void updateActions() {
        const bool jump=!task.sessionUrl().isEmpty(), available=hasLogs(task);
        session->setEnabled(jump);
        session->setToolTip(jump ? "在 Codex 中打开会话" : task.ephemeral ? "临时会话未保存" : "没有可打开的会话");
        logs->setEnabled(available);
        logs->setToolTip(available ? "查看本地任务日志" : "本地日志不可用或已清理");
        summary->bind(task,jump || available);
    }
    void bind(const Task &record, QDate today) {
        if (task.id!=record.id) {
            summary->setDown(false);
            session->setDown(false);
            logs->setDown(false);
        }
        task=record;
        setObjectName("historyRow-"+task.id);
        const auto start=task.started>0 ? QDateTime::fromMSecsSinceEpoch(task.started) : QDateTime();
        const auto d=start.date();
        date->setText(!start.isValid() ? "—" : d==today ? "今天" : d==today.addDays(-1) ? "昨天" :
                      d.toString(d.year()==today.year() ? "MM/dd" : "yyyy/MM/dd"));
        clock->setText(start.toString("HH:mm:ss"));
        date->setToolTip(start.toString("yyyy-MM-dd HH:mm:ss"));
        const bool done=task.state=="completed", failed=task.state=="failed", cancelled=task.state=="cancelled";
        result->setText(done ? "已完成" : failed ? "失败" : cancelled ? "已取消" : "未知");
        const QString fg=done ? "#087664" : failed ? "#b83449" : cancelled ? "#52687d" : "#8f5a1c";
        const QString bg=done ? "#def5ee" : failed ? "#ffebef" : cancelled ? "#edf1f6" : "#fff2dc";
        result->setStyleSheet("color:"+fg+"; background:"+bg+"; border-radius:12px;");
        result->setToolTip(!done && !failed && !cancelled ? QString("本地记录未确认任务结果") :
                           Qt::convertFromPlainText(task.error));
        const auto elapsed=task.duration();
        duration->setText(duration->fontMetrics().elidedText(elapsed,Qt::ElideRight,durationWidth-5));
        duration->setToolTip(elapsed);
        tokens->setText(tokens->fontMetrics().elidedText(Art::tokens(task.tokens.total),Qt::ElideRight,tokensWidth-5));
        tokens->setToolTip(tokenTip(task.tokens));
        updateActions();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (underMouse()) p.fillRect(rect(),QColor("#f5fafc"));
        p.setPen(QColor("#eaf0f5"));
        p.drawLine(18,height()-1,width()-12,height()-1);
    }
};

HistoryPage::HistoryPage(QWidget *parent) : QWidget(parent) {
    auto *pageLayout=new QVBoxLayout(this);
    pageLayout->setContentsMargins(26,24,26,20);
    pageLayout->setSpacing(0);
    auto *head=new QHBoxLayout;
    head->setSpacing(12);
    head->addWidget(Art::label("历史记录",24,"#172c41",QFont::Bold));
    count=Art::label("",13,"#246297",QFont::DemiBold);
    count->setObjectName("historyCount");
    count->setStyleSheet("color:#246297; background:#e3effc; padding:5px 10px; border-radius:8px;");
    head->addWidget(count);
    head->addStretch();
    auto *range=rangeButtons({0,1,7,30},0,"historyDays-",[this](int d){days=d; filter();});
    allDates=range->findChild<QAbstractButton*>("historyDays-0");
    head->addWidget(range);
    pageLayout->addLayout(head);
    pageLayout->addSpacing(18);

    auto *tools=new QHBoxLayout;
    tools->setSpacing(10);
    search=new QLineEdit;
    search->setObjectName("historySearch");
    search->setClearButtonEnabled(true);
    search->setPlaceholderText("搜索任务、项目、模型或会话 ID");
    search->setToolTip("搜索标题、目录、来源、PID、模型、Effort、任务或会话 ID  (Ctrl+K)");
    search->setFixedHeight(38);
    search->setFont(Art::font(14));
    search->addAction(Art::icon("search","#7990a5"),QLineEdit::LeadingPosition);
    tools->addWidget(search,1);
    client=clientFilter("historyClient");
    tools->addWidget(client);
    status=filterBox("historyStatus","按任务结果筛选",135);
    status->addItem(Art::icon("all","#536d83",16),"全部状态","");
    status->addItem(Art::icon("check","#14836e",16),"已完成","completed");
    status->addItem(Art::icon("error","#bd4657",16),"失败","failed");
    status->addItem(Art::icon("cancel","#657c90",16),"已取消","cancelled");
    status->addItem(Art::icon("clock","#996321",16),"未知","offline");
    tools->addWidget(status);
    reset=Art::button("重置筛选","resume","#526d83");
    reset->setObjectName("historyReset");
    reset->setFixedHeight(38);
    tools->addWidget(reset);
    pageLayout->addLayout(tools);
    pageLayout->addSpacing(14);

    auto *card=new QFrame;
    card->setObjectName("card");
    auto *table=new QVBoxLayout(card);
    table->setContentsMargins(2,2,2,6);
    table->setSpacing(0);
    auto *columns=new QHBoxLayout;
    columns->setContentsMargins(18,0,18,0);
    columns->setSpacing(0);
    auto column=[columns](const QString &title,int width) {
        auto *label=Art::label(title,13,"#526d84",QFont::Medium);
        label->setFixedHeight(44);
        if (width) label->setFixedWidth(width);
        columns->addWidget(label,width ? 0 : 1);
    };
    column("开始时间 ↓",timeWidth);
    column("任务 / 来源 / 项目 / 模型",0);
    column("状态",stateWidth);
    column("时长",durationWidth);
    column("本轮 Token",tokensWidth);
    column("操作",actionsWidth);
    table->addLayout(columns);
    table->addWidget(divider());
    body=new QStackedWidget;
    scroll=new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->verticalScrollBar()->setStyleSheet("QScrollBar::handle:vertical:disabled { background:transparent; }");
    auto *items=new QWidget;
    auto *list=new QVBoxLayout(items);
    list->setContentsMargins(0,0,0,0);
    list->setSpacing(0);
    for (int i=0;i<pageSize;++i) {
        auto *row=new Row(this);
        rows.append(row);
        list->addWidget(row);
    }
    list->addStretch();
    scroll->setWidget(items);
    body->addWidget(scroll);
    auto *empty=new QWidget;
    auto *blank=new QVBoxLayout(empty);
    blank->setContentsMargins(18,0,18,12);
    blank->setAlignment(Qt::AlignCenter);
    blank->setSpacing(10);
    auto *glyph=new QLabel;
    glyph->setFixedSize(60,60);
    glyph->setAlignment(Qt::AlignCenter);
    glyph->setPixmap(Art::icon("clock","#118475",30).pixmap(QSize(30,30),devicePixelRatioF()));
    glyph->setStyleSheet("background:#e4f6f1; border-radius:20px;");
    blank->addWidget(glyph,0,Qt::AlignHCenter);
    emptyTitle=Art::label("",18,"#192f44",QFont::Bold);
    emptyHint=Art::label("",14,"#536d82");
    blank->addWidget(emptyTitle,0,Qt::AlignHCenter);
    blank->addWidget(emptyHint,0,Qt::AlignHCenter);
    body->addWidget(empty);
    table->addWidget(body,1);
    pageLayout->addWidget(card,1);
    pageLayout->addSpacing(12);

    auto *bottom=new QHBoxLayout;
    bottom->setSpacing(10);
    footer=Art::label("",13,"#536e84");
    footer->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    bottom->addWidget(footer,1);
    prev=Art::button("上一页","","");
    prev->setObjectName("historyPrev");
    next=Art::button("下一页","","");
    next->setObjectName("historyNext");
    pageNumber=Art::label("",13,"#334c63",QFont::DemiBold);
    pageNumber->setObjectName("historyPages");
    pageNumber->setAlignment(Qt::AlignCenter);
    pageNumber->setMinimumWidth(50);
    bottom->addWidget(prev);
    bottom->addWidget(pageNumber);
    bottom->addWidget(next);
    pageLayout->addLayout(bottom);

    connect(search,&QLineEdit::textChanged,this,[this]{filter();});
    connect(client,&QComboBox::currentIndexChanged,this,[this]{filter();});
    connect(status,&QComboBox::currentIndexChanged,this,[this]{filter();});
    connect(reset,&QPushButton::clicked,this,[this]{
        QSignalBlocker quietSearch(search), quietStatus(status), quietClient(client);
        search->clear();
        client->setCurrentIndex(0);
        client->setToolTip("按调用来源筛选");
        status->setCurrentIndex(0);
        allDates->setChecked(true);
        days=0;
        filter();
    });
    connect(prev,&QPushButton::clicked,this,[this]{--page; display(true);});
    connect(next,&QPushButton::clicked,this,[this]{++page; display(true);});
    auto *midnight=new QTimer(this);
    connect(midnight,&QTimer::timeout,this,[this]{
        if (isVisible() && today!=QDate::currentDate()) filter(false);
    });
    midnight->start(60000);
    filter();
}

void HistoryPage::setTasks(const QList<Task> &records) {
    tasks=records;
    updateClientFilter(client,tasks);
    filter(false);
}

void HistoryPage::focusSearch() {
    search->setFocus();
    search->selectAll();
}

void HistoryPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // Refresh dates and log availability after the window has been in the tray.
    filter(false);
}

void HistoryPage::filter(bool resetPage) {
    today=QDate::currentDate();
    const auto from=today.addDays(1-days).startOfDay().toMSecsSinceEpoch();
    const auto until=today.addDays(1).startOfDay().toMSecsSinceEpoch();
    const auto state=status->currentData().toString();
    const auto source=client->currentData().toString();
    const auto query=search->text().trimmed();
    const auto pathQuery=QDir::fromNativeSeparators(query);
    matches.clear();
    for (int i=0;i<tasks.size();++i) {
        const auto &t=tasks.at(i);
        if (days && (t.started<from || t.started>=until)) continue;
        if (!state.isEmpty() && state!=t.state) continue;
        if (!matchesClient(t,source)) continue;
        if (!query.isEmpty()) {
            auto found=[&](const QString &s){ return s.contains(query,Qt::CaseInsensitive); };
            if (!found(t.title) && !QDir::fromNativeSeparators(t.cwd).contains(pathQuery,Qt::CaseInsensitive) &&
                !QDir::fromNativeSeparators(t.worktree).contains(pathQuery,Qt::CaseInsensitive) && !found(t.id) &&
                !found(t.session) && !found(t.settings.model) && !found(t.settings.effort) &&
                !found(t.tool) && !found(toolFor(t)) && !found(clientLabel(t.clientName,t.pid))) continue;
        }
        matches.append(i);
    }
    const bool filtering=!search->text().isEmpty() || !state.isEmpty() || !source.isEmpty() || days;
    reset->setEnabled(filtering);
    count->setText(filtering ? QString("%1 / %2 条").arg(matches.size()).arg(tasks.size()) :
                               QString("%1 条记录").arg(matches.size()));
    if (resetPage) page=0;
    display(resetPage);
}

void HistoryPage::display(bool scrollToTop) {
    const int total=int(matches.size());
    const int pages=(total+pageSize-1)/pageSize;
    page=qBound(0,page,qMax(0,pages-1));
    const int begin=page*pageSize;
    const int end=qMin(total,begin+pageSize);
    for (int i=0;i<rows.size();++i) {
        auto *row=rows.at(i);
        if (begin+i<end) row->bind(tasks.at(matches.at(begin+i)),today);
        else row->setObjectName(QString());
        row->setVisible(begin+i<end);
    }
    body->setCurrentIndex(total ? 0 : 1);
    if (!total) {
        emptyTitle->setText(tasks.isEmpty() ? "暂无历史记录" : "没有匹配的任务");
        emptyHint->setText(tasks.isEmpty() ? "本机 MCP 任务结束后，记录会出现在这里。" :
                                             "请调整日期、调用来源、任务状态或搜索词。");
    }
    prev->setEnabled(page>0);
    next->setEnabled(page+1<pages);
    pageNumber->setText(total ? QString("%1 / %2").arg(page+1).arg(pages) : "—");
    footer->setText(total ? QString("第 %1–%2 条，共 %3 条   ·   本地时间").arg(begin+1).arg(end).arg(total) :
                            "本地历史记录");
    if (scrollToTop) scroll->verticalScrollBar()->setValue(0);
}
