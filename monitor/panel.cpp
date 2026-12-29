#include "panel.h"
#include "art.h"
#include "details.h"
#include "quota.h"
#include "limits.h"
#include "archive.h"
#include "historypage.h"
#include "usage.h"
#include <algorithm>

static QWidget *gap(int width) {
    auto *w = new QWidget;
    w->setFixedWidth(width);
    return w;
}
static QFrame *card() {
    auto *w = new QFrame;
    w->setObjectName("card");
    return w;
}
static QString elided(const QString &s, int width, const QFont &f) {
    return QFontMetrics(f).elidedText(s, Qt::ElideRight, qMax(0, width));
}
static const QList<QString> states{"all","running","completed","failed","cancelled"};
static const QMap<QString,QString> captions{{"all","全部任务"},{"running","运行中"},{"completed","已完成"},
    {"failed","失败"},{"cancelled","已取消"},{"offline","已断开"}};
static const QMap<QString,QString> symbols{{"all","all"},{"running","pulse"},{"completed","check"},
    {"failed","error"},{"cancelled","cancel"}};

class Sidebar final : public QWidget {
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QLinearGradient g(0,0,0,height());
        g.setColorAt(0,QColor("#142538"));
        g.setColorAt(1,QColor("#101c2d"));
        p.fillRect(rect(),g);
        QRadialGradient glow(0, height(),190);
        glow.setColorAt(0,QColor(16,193,167,31));
        glow.setColorAt(1,QColor(16,193,167,0));
        p.fillRect(rect(),glow);
        p.setPen(QPen(QColor(127,204,200,22),1.1));
        for(int i=0;i<6;++i) {
            QPainterPath path;
            path.moveTo(-10,height()-63-i*7);
            path.cubicTo(72,height()-192-i*8,135,height()+36-i*7,241,height()-102-i*6);
            p.drawPath(path);
        }
    }
};

class Navigation final : public QAbstractButton {
public:
    QString glyph, badge;
    bool instance = false;
    Navigation(QString name, QString icon, bool isInstance = false) : glyph(icon), instance(isInstance) {
        setText(name);
        setFixedHeight(icon=="dot" ? 49 : instance ? 34 : 38);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setCheckable(true);
    }
    void display(bool selected, const QString &number) {
        setChecked(selected);
        if (badge != number) { badge = number; update(); }
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF area = QRectF(rect()).adjusted(1,1,-1,-1);
        const bool selected = isChecked();
        const QString ink = selected ? "#61e7d2" : "#b6c7d8";
        const int c = height()/2;
        p.setPen(hasFocus() ? QPen(QColor("#41857f")) : QPen(Qt::NoPen));
        p.setBrush(selected ? QColor("#194246") : underMouse() ? QColor("#22374b") : QColor(Qt::transparent));
        p.drawRoundedRect(area,9,9);
        if (glyph == "dot" || glyph == "cooldown") {
            p.setBrush(QColor(glyph == "dot" ? "#53ceb5" : "#ffb84b"));
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPoint(22,c),4,4);
        } else Art::icon(glyph,ink,18).paint(&p,13,c-9,18,18);
        p.setFont(Art::font(12,QFont::DemiBold));
        int w = qMax(24,p.fontMetrics().horizontalAdvance(badge) + 12);
        p.setPen(QColor(selected ? "#e4fffa" : "#d1dce8"));
        if (glyph=="dot" || glyph=="cooldown") {
            const int space=width()-47-w;
            p.setFont(Art::font(13,QFont::DemiBold));
            p.drawText(35,c-2,elided(text().section('\n',0,0),space,p.font()));
            p.setPen(QColor(selected ? "#92d8cf" : "#9bb1c7"));
            p.setFont(Art::font(12));
            p.drawText(35,c+15,text().section('\n',1,1));
        } else {
            p.setFont(Art::font(instance ? 13 : 14,selected ? QFont::DemiBold : QFont::Medium));
            p.drawText(QRect(43,0,width()-87,height()),Qt::AlignVCenter,text());
        }
        p.setFont(Art::font(12,QFont::DemiBold));
        if (!instance && !badge.isEmpty()) {
            p.setBrush(selected ? QColor("#235b59") : QColor("#26394c"));
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(QRectF(width()-12-w,c-10,w,20),6,6);
        }
        p.setPen(QColor(selected ? "#78ecda" : "#a4bad0"));
        p.drawText(QRect(width()-12-w,0,w,height()),Qt::AlignCenter,badge);
    }
};

class Metric final : public QWidget {
    QString caption, symbol, color, bg;
    int value = 0, total = 0;
    bool online;
public:
    Metric(QString title, QString icon, QString ink, QString tint)
        :caption(title),symbol(icon),color(ink),bg(tint),online(icon=="server") {
        setMinimumHeight(66);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    }
    void set(int n, int max = 0) {
        if (n == value && total == max) return;
        value=n; total=max; update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const int c = height()/2;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(bg));
        p.drawRoundedRect(QRectF(21,c-17,34,34),10,10);
        Art::icon(symbol,color,20).paint(&p,28,c-10,20,20);
        p.setPen(QColor("#607285"));
        p.setFont(Art::font(13,QFont::Medium));
        p.drawText(QRect(67,c-23,width()-71,19),Qt::AlignVCenter,caption);
        auto number = QString::number(value);
        p.setFont(Art::font(21,QFont::DemiBold));
        p.setPen(QColor("#182a3d"));
        p.drawText(67,c+18,number);
        int left = 67+p.fontMetrics().horizontalAdvance(number)+7;
        p.setFont(Art::font(14,QFont::Medium));
        p.setPen(QColor("#8292a2"));
        const auto suffix = online ? "个" : "/ "+QString::number(total);
        p.drawText(left,c+17,suffix);
        if (left+p.fontMetrics().horizontalAdvance(suffix)+88 < width() && !online) {
            double fraction = total ? double(value)/total : 0;
            const double start=width()-75;
            p.setPen(Qt::NoPen);
            for(int i=0;i<10;++i) {
                p.setBrush(i < qCeil(10*fraction) ? QColor(color) : QColor("#e7edf3"));
                p.drawRoundedRect(QRectF(start+i*5.5,c+6,3.5,14),1.6,1.6);
            }
        }
    }
};

class EmptyArt final : public QWidget {
public:
    EmptyArt() { setFixedSize(178,116); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#eef8f7")); p.drawEllipse(QRectF(34,5,110,110));
        p.setBrush(QColor("#ddf1ef")); p.drawEllipse(QRectF(45,16,88,88));
        p.save();
        p.translate(90,54); p.rotate(9);
        p.setPen(QPen(QColor("#a4d7cd"),1.5)); p.setBrush(QColor("#c2e9e3"));
        p.drawRoundedRect(QRectF(-37,-27,82,58),10,10);
        p.restore();
        p.setBrush(QColor("#ffffff")); p.setPen(QPen(QColor("#7eacc0"),1.5));
        p.drawRoundedRect(QRectF(43,28,84,57),10,10);
        p.setPen(QPen(QColor("#c4dae1"),1.2)); p.drawLine(44,43,126,43);
        p.setPen(Qt::NoPen); p.setBrush(QColor("#85b4be"));
        for (int i=0;i<3;++i) p.drawEllipse(QPointF(53+i*6,36),1.7,1.7);
        p.setPen(QPen(QColor("#168e82"),2.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.drawPolyline(QPolygonF{{55,65},{68,65},{75,54},{84,73},{92,61},{98,65},{109,65}});
        p.setBrush(QColor("#1eb69a")); p.setPen(QPen(Qt::white,3));
        p.drawEllipse(QPoint(124,82),15,15);
        p.setPen(QPen(Qt::white,2,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(124,76,124,83); p.drawLine(124,83,129,85);
        p.setPen(QPen(QColor("#78c9ba"),2,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(24,53,32,53); p.drawLine(28,49,28,57);
        p.drawLine(147,31,155,31); p.drawLine(151,27,151,35);
    }
};

static constexpr int StatusWidth=92, TimeWidth=92, TokenWidth=105, ActionsWidth=198;

class RowTitle final : public QAbstractButton {
public:
    Task task;
    RowTitle() {
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        setCursor(Qt::PointingHandCursor);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const int center=height()/2;
        const int x=width()>=280 ? 49 : 0;
        const auto symbol = task.tool == "codex_exec" ? QString("terminal") : task.tool.mid(6);
        const auto hue = symbol=="review" ? "#795ec5" : symbol=="fork" ? "#b0761f" : symbol=="resume" ? "#148578" : "#486fba";
        const auto bg = symbol=="review" ? "#f1edfd" : symbol=="fork" ? "#fff4df" : symbol=="resume" ? "#e1f5ee" : "#edf3fc";
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(bg));
        if (x) {
            p.drawRoundedRect(QRectF(0,center-18,36,36),10,10);
            Art::icon(symbol,hue,19).paint(&p,8,center-10,20,20);
        }
        p.setFont(Art::font(14,QFont::DemiBold));
        p.setPen(QColor(underMouse() || hasFocus() ? "#078675" : "#1d3246"));
        p.drawText(x,center-14,elided(task.title,width()-x-11,p.font()));
        p.setFont(Art::font(12));
        p.setPen(QColor("#718599"));
        const QString separator=width()-x<300 ? " · " : "  ·  ";
        const auto tail=separator+task.toolName()+separator+"PID "+QString::number(task.pid);
        const int available=width()-x-11-p.fontMetrics().horizontalAdvance(tail);
        const auto caller=elided(clientLabel(task.clientName),qMax(38,available-54),p.font());
        const auto name=elided(task.project(),available-p.fontMetrics().horizontalAdvance(caller+separator),p.font());
        p.drawText(x,center+5,(name.isEmpty()?QString():name+separator)+caller+tail);
        const auto &s=task.settings;
        p.setFont(Art::font(12,QFont::Medium));
        const QString effort=s.effort.isEmpty() ? "—" : s.effort;
        const QString sep=width()<235 ? " · " : "  ·  ";
        const QString suffix=sep+effort+sep+s.accessText();
        const QString model=s.model.isEmpty() ? "模型未报告" : s.model;
        const QString prefix=s.observed ? "" : width()<235 ? "参数 " : "参数  ";
        p.setPen(QColor(s.observed ? "#276778" : "#718599"));
        const int space=width()-x-11-p.fontMetrics().horizontalAdvance(prefix+suffix);
        const auto modelText=elided(model,space,p.font());
        p.drawText(x,center+24,elided(prefix+(modelText.isEmpty()?"…":modelText)+suffix,width()-x-9,p.font()));
    }
};

class TaskRow final : public QWidget {
public:
    Task item;
    RowTitle *name;
    QLabel *status, *duration, *tokens;
    QPushButton *jump, *log, *stop;
    TaskRow(Panel *panel, const Task &task) {
        setObjectName("row-"+task.id);
        setFixedHeight(80);
        setAttribute(Qt::WA_Hover);
        auto *line = new QHBoxLayout(this);
        line->setContentsMargins(20,0,10,0);
        line->setSpacing(0);
        name = new RowTitle;
        line->addWidget(name,1);
        status = Art::label("",12,"#748599",QFont::Medium);
        status->setAlignment(Qt::AlignCenter);
        status->setFixedSize(72,26);
        line->addWidget(status);
        line->addWidget(gap(StatusWidth-72));
        duration = Art::label("",13,"#45596c");
        duration->setFont(Art::font(13,QFont::Normal,true));
        duration->setFixedWidth(TimeWidth);
        line->addWidget(duration);
        tokens=Art::label("",13,"#38536b");
        tokens->setObjectName("tokenTotal");
        tokens->setFont(Art::font(13,QFont::Normal,true));
        tokens->setFixedWidth(TokenWidth);
        line->addWidget(tokens);
        auto *actions = new QWidget;
        actions->setFixedWidth(ActionsWidth);
        auto *buttons = new QHBoxLayout(actions);
        buttons->setContentsMargins(0,0,0,0);
        buttons->setSpacing(5);
        jump = Art::button("会话","open","#087765","session");
        jump->setFixedWidth(85);
        jump->setObjectName("openSession");
        log = Art::button("日志","logs","#47637b","plain");
        log->setObjectName("viewLogs");
        log->setFixedWidth(66);
        stop = Art::button("","stop","#D4515D","danger");
        stop->setFixedWidth(32);
        stop->setIcon(Art::icon("stop","#D4515D",18));
        stop->setIconSize({18,18});
        stop->setToolTip("取消任务");
        stop->setAccessibleName("取消任务");
        stop->setObjectName("cancelTask");
        buttons->addWidget(jump);
        buttons->addWidget(log);
        buttons->addWidget(stop);
        buttons->addStretch();
        line->addWidget(actions);
        connect(jump,&QPushButton::clicked,this,[this,panel]{panel->openSession(item);});
        connect(log,&QPushButton::clicked,this,[this,panel]{panel->logs(item);});
        connect(stop,&QPushButton::clicked,this,[this,panel]{panel->confirmCancel(item);});
        connect(name,&QAbstractButton::clicked,this,[this,panel]{
            if(item.sessionUrl().isEmpty()) panel->logs(item); else panel->openSession(item);
        });
        refresh(task);
    }
    void refresh(const Task &t) {
        duration->setText(t.duration());
        const auto &u=t.tokens;
        if (item.id.isEmpty() || u!=item.tokens || item.state!=t.state) {
            tokens->setText(elided(Art::tokens(u.total),TokenWidth-6,tokens->font()));
            tokens->setToolTip(QString("本轮 Token  %1\n输入  %2    其中缓存  %3\n输出  %4    其中推理  %5\n%6")
                .arg(Art::tokens(u.total),Art::tokens(u.input),Art::tokens(u.cached),
                     Art::tokens(u.output),Art::tokens(u.reasoning),
                     t.inheritsHistory() && u.total<0 ? "未匹配到本轮记录，已排除会话累计值" :
                     t.state=="completed"?"— 表示未报告":"仅统计目前已记录的用量"));
        }
        if (!item.id.isEmpty() && item.state == t.state && item.session == t.session &&
            item.clientName==t.clientName && item.pid==t.pid &&
            item.stopping == t.stopping && item.finishing == t.finishing && item.settings==t.settings) { item=t; return; }
        item=t;
        name->task=t;
        name->setAccessibleName(t.title);
        name->setAccessibleDescription(clientLabel(t.clientName,t.pid)+"  "+t.settings.description());
        name->setToolTip(Qt::convertFromPlainText(t.title+"\n"+QDir::toNativeSeparators(t.cwd)+"\n"+
            clientLabel(t.clientName,t.pid)+"\n"+
            QDateTime::fromMSecsSinceEpoch(t.started).toString("yyyy-MM-dd HH:mm:ss")+"\n\n"+t.settings.description()));
        name->update();
        bool active=t.state=="running", good=t.state=="completed", bad=t.state=="failed";
        QString ink=active?"#087869":good?"#3565b4":bad?"#bf4051":"#697c8f";
        QString bg=active?"#e0f6ef":good?"#eaf1fd":bad?"#ffebef":"#eff2f6";
        status->setText((active && !t.stopping ? "● " : "")+
            (active && t.stopping ? "取消中" : t.finishing ? "收尾中" : captions.value(t.state,"未知")));
        status->setStyleSheet("color:"+ink+"; background:"+bg+"; border-radius: 12px;");
        stop->setVisible(active);
        stop->setEnabled(t.canCancel());
        const bool link = !t.sessionUrl().isEmpty();
        jump->setEnabled(link);
        jump->setIcon(link ? Art::icon("open","#087765",15) : QIcon());
        jump->setText(link ? "会话" : t.ephemeral ? "临时会话" : active ? "连接中" : "无会话");
        jump->setToolTip(link ? "在 Codex 中打开会话" : t.ephemeral ? "临时任务没有保存会话，可查看日志" : "尚未获得可打开的会话 ID");
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if(underMouse()) p.fillRect(rect(),QColor("#f6fafc"));
        p.setPen(QColor("#edf1f5"));
        p.drawLine(18,height()-1,width()-16,height()-1);
    }
};

QWidget *Panel::side() {
    auto *bar = new Sidebar;
    bar->setFixedWidth(206);
    auto *left = new QVBoxLayout(bar);
    left->setContentsMargins(14,22,14,16);
    left->setSpacing(3);
    auto *brand = new QHBoxLayout;
    brand->setSpacing(11);
    brand->setContentsMargins(10,0,0,0);
    auto *logo = new QLabel;
    logo->setPixmap(Art::logo().pixmap(QSize(40,40),devicePixelRatioF()));
    brand->addWidget(logo);
    auto *wordmark = new QVBoxLayout;
    wordmark->setSpacing(0);
    auto *app = Art::label("Codex CLI",20,"#ffffff",QFont::Bold);
    auto *subtitle = Art::label("MCP CONSOLE",10,"#8faec3",QFont::DemiBold);
    auto f=subtitle->font(); f.setLetterSpacing(QFont::AbsoluteSpacing,2.0); subtitle->setFont(f);
    wordmark->addWidget(app);
    wordmark->addWidget(subtitle);
    brand->addLayout(wordmark);
    brand->addStretch();
    left->addLayout(brand);
    left->addSpacing(14);
    auto *section=Art::label("任务视图",12,"#829bb2",QFont::Medium);
    section->setContentsMargins(12,0,0,6);
    left->addWidget(section);
    for(const auto &id : states) {
        auto *nav = new Navigation(captions[id],symbols[id]);
        views.insert(id,nav);
        nav->setObjectName("nav-"+id);
        left->addWidget(nav);
        connect(nav,&QAbstractButton::clicked,this,[=,this]{
            filter=id;
            pages->setCurrentIndex(0);
            listArea->verticalScrollBar()->setValue(0);
            updatePanel();
        });
    }
    left->addSpacing(6);
    auto *rule=new QFrame;
    rule->setStyleSheet("background:#2b3b4e;");
    rule->setFixedHeight(1);
    left->addWidget(rule);
    left->addSpacing(4);
    historyNav=new Navigation("历史记录","history");
    historyNav->setObjectName("nav-history");
    usageNav=new Navigation("用量统计","chart");
    usageNav->setObjectName("nav-usage");
    left->addWidget(historyNav);
    left->addWidget(usageNav);
    connect(historyNav,&QAbstractButton::clicked,this,[this]{showPage("history");});
    connect(usageNav,&QAbstractButton::clicked,this,[this]{showPage("usage");});
    left->addSpacing(9);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(12,0,17,4);
    head->addWidget(Art::label("MCP 实例",12,"#829bb2",QFont::Medium));
    head->addStretch();
    instanceCount = Art::label("0",12,"#8CA6BB",QFont::Medium);
    head->addWidget(instanceCount);
    left->addLayout(head);
    auto *all = new Navigation("全部实例","stack",true);
    all->setObjectName("source-all");
    left->addWidget(all);
    connect(all,&QAbstractButton::clicked,this,[this]{source.clear(); pages->setCurrentIndex(0); updatePanel();});
    sources.insert("",all);
    auto *sourceArea = new QScrollArea;
    sourceArea->setWidgetResizable(true);
    sourceArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *items = new QWidget;
    sourceList = new QVBoxLayout(items);
    sourceList->setContentsMargins(0,0,0,0);
    sourceList->setAlignment(Qt::AlignTop);
    sourceList->setSpacing(1);
    sourceArea->setWidget(items);
    left->addWidget(sourceArea,1);
    configNav = new Navigation("运行配置","sliders");
    configNav->setObjectName("nav-limits");
    configNav->setToolTip("调整并发与任务限制  (Ctrl+,)");
    left->addWidget(configNav);
    connect(configNav,&QAbstractButton::clicked,this,[this]{showPage("settings");});
    connect(new QShortcut(QKeySequence("Ctrl+,"),this),&QShortcut::activated,this,[this]{showPage("settings");});
    liveLabel = Art::label("",12,"#82d9c8",QFont::Medium);
    liveLabel->setContentsMargins(13,4,0,0);
    left->addWidget(liveLabel);
    return bar;
}

QWidget *Panel::body() {
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(30,27,30,16);
    layout->setSpacing(0);
    auto *header = new QHBoxLayout;
    header->setSpacing(10);
    title = Art::label("",24,"#17293a",QFont::Bold);
    header->addWidget(title);
    header->addStretch();
    search = new QLineEdit;
    search->setObjectName("search");
    search->setFont(Art::font(13));
    search->setPlaceholderText("搜索任务、项目或 ID");
    search->setClearButtonEnabled(true);
    search->addAction(Art::icon("search","#8799aa",17),QLineEdit::LeadingPosition);
    search->setFixedSize(242,37);
    search->setToolTip("搜索任务、项目、来源、PID、ID、模型、Effort 或权限  (Ctrl+K)");
    connect(new QShortcut(QKeySequence("Ctrl+K"),this),&QShortcut::activated,this,[this]{
        if (pages->currentWidget()==historyPage) { historyPage->focusSearch(); return; }
        pages->setCurrentIndex(0);
        updatePanel();
        search->setFocus(); search->selectAll();
    });
    connect(search,&QLineEdit::textChanged,this,[this]{updatePanel();});
    header->addWidget(search);
    auto *pin=Art::button("置顶","pin","#52677b");
    pin->setFixedSize(78,37);
    pin->setCheckable(true);
    pin->setToolTip("保持窗口在最前面");
    connect(pin,&QPushButton::toggled,this,[this](bool active){
        setWindowFlag(Qt::WindowStaysOnTopHint,active);
        show();
    });
    header->addWidget(pin);
    layout->addLayout(header);
    layout->addSpacing(18);
    auto *metrics = card();
    auto *summary = new QVBoxLayout(metrics);
    summary->setContentsMargins(1,0,1,0);
    summary->setSpacing(0);
    summary->addWidget(new QuotaBar);
    auto *split=new QFrame;
    split->setFixedHeight(1);
    split->setStyleSheet("background:#e6ecf2;");
    summary->addWidget(split);
    auto *values = new QHBoxLayout;
    summary->addLayout(values);
    values->setContentsMargins(1,0,1,0);
    values->setSpacing(0);
    online = new Metric("在线实例","server","#7662b6","#f0edfb");
    workload = new Metric("并发占用","pulse","#098978","#e0f6f1");
    rate = new Metric("近一小时启动","clock","#4c72b8","#eaf1fc");
    for(auto *section : {workload,rate,online}) {
        if(section != workload) {
            auto *divider = new QFrame;
            divider->setFixedSize(1,36);
            divider->setStyleSheet("background:#e6ecf2;");
            values->addWidget(divider);
        }
        values->addWidget(section,1);
    }
    metrics->setFixedHeight(155);
    layout->addWidget(metrics);
    layout->addSpacing(17);
    auto *cardWidget = card();
    auto *stack = new QVBoxLayout(cardWidget);
    stack->setContentsMargins(2,2,2,7);
    stack->setSpacing(0);
    auto *columns = new QHBoxLayout;
    columns->setContentsMargins(22,0,10,0);
    columns->setSpacing(0);
    for(auto pair : {qMakePair(QString("任务 / 项目"),0),qMakePair(QString("状态"),StatusWidth),
                      qMakePair(QString("运行时长"),TimeWidth),qMakePair(QString("本轮 Token"),TokenWidth),
                      qMakePair(QString("操作"),ActionsWidth)}) {
        auto *label=Art::label(pair.first,12,"#627589",QFont::DemiBold);
        label->setFixedHeight(45);
        if (pair.second) label->setFixedWidth(pair.second);
        columns->addWidget(label,pair.second?0:1);
    }
    stack->addLayout(columns);
    auto *rule = new QFrame;
    rule->setFixedHeight(1);
    rule->setStyleSheet("background:#e7ecf1;");
    stack->addWidget(rule);
    table = new QStackedWidget;
    listArea = new QScrollArea;
    listArea->setWidgetResizable(true);
    listArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *items = new QWidget;
    rowList = new QVBoxLayout(items);
    rowList->setContentsMargins(0,0,0,0);
    rowList->setSpacing(0);
    rowList->setAlignment(Qt::AlignTop);
    listArea->setWidget(items);
    table->addWidget(listArea);
    auto *empty = new QWidget;
    auto *placeholder = new QVBoxLayout(empty);
    placeholder->setContentsMargins(20,0,20,22);
    placeholder->setSpacing(10);
    placeholder->addStretch();
    placeholder->addWidget(new EmptyArt,0,Qt::AlignHCenter);
    emptyTitle=Art::label("",18,"#1c384b",QFont::DemiBold);
    emptyHint=Art::label("",13,"#738699");
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyHint->setWordWrap(true);
    placeholder->addWidget(emptyTitle,0,Qt::AlignHCenter);
    placeholder->addWidget(emptyHint);
    placeholder->addStretch();
    table->addWidget(empty);
    stack->addWidget(table,1);
    layout->addWidget(cardWidget,1);
    layout->addSpacing(12);
    auto *bottom = new QHBoxLayout;
    footer=Art::label("",12,"#6e8296");
    bottom->addWidget(footer);
    bottom->addStretch();
    bottom->addWidget(Art::label("关闭窗口后在系统托盘运行",12,"#8192a5"));
    layout->addLayout(bottom);
    return content;
}

Panel::Panel(Hub &sourceHub) : hub(sourceHub),filter("all") {
    setWindowTitle("Codex CLI MCP Console");
    setMinimumSize(960,612);
    resize(1190,844);
    auto rect = screen()->availableGeometry();
    resize(qMin(rect.width()-28,width()),qMin(rect.height()-42,height()));
    move(rect.center()-QPoint(width()/2,height()/2));
    auto *canvas = new QWidget;
    canvas->setObjectName("canvas");
    setCentralWidget(canvas);
    auto *row = new QHBoxLayout(canvas);
    row->setContentsMargins(0,0,0,0);
    row->setSpacing(0);
    row->addWidget(side());
    pages = new QStackedWidget;
    pages->addWidget(body());
    limitsPage = new LimitsPage(hub);
    pages->addWidget(limitsPage);
    historyPage=new HistoryPage;
    usagePage=new UsagePage(hub.configDirectory());
    pages->addWidget(historyPage);
    pages->addWidget(usagePage);
    archive=new HistoryArchive(hub,this);
    connect(historyPage,&HistoryPage::logs,this,&Panel::logs);
    connect(historyPage,&HistoryPage::openSession,this,&Panel::openSession);
    connect(archive,&HistoryArchive::changed,this,[this]{
        historyNav->display(pages->currentWidget()==historyPage,QString::number(archive->tasks().size()));
        historyPage->setTasks(archive->tasks());
        usagePage->setTasks(archive->tasks());
    });
    connect(archive,&HistoryArchive::warning,this,&Panel::showMessage);
    connect(usagePage,&UsagePage::refreshRequested,archive,&HistoryArchive::refresh);
    row->addWidget(pages,1);
    connect(limitsPage,&LimitsPage::draftChanged,this,[this]{
        configNav->display(pages->currentWidget()==limitsPage,limitsPage->dirty() ? "•" : "");
    });
    toast = Art::label("",13,"#ffffff",QFont::Medium);
    toast->setParent(canvas);
    toast->hide();
    toast->setStyleSheet("background:#162c3c; color:white; padding:10px 17px; border-radius:8px;");
    toastTimer.setSingleShot(true);
    connect(&toastTimer,&QTimer::timeout,toast,&QWidget::hide);
    connect(&hub,&Hub::changed,this,&Panel::updatePanel);
    connect(&hub,&Hub::activated,this,[this](const QString &page){
        showPage(page);
        restore();
    });
    connect(&hub,&Hub::notification,this,&Panel::showMessage);
    initTray();
    updatePanel();
}

Panel::~Panel() { tray.hide(); }

void Panel::showPage(const QString &name) {
    if (name=="settings") pages->setCurrentWidget(limitsPage);
    else if (name=="history") pages->setCurrentWidget(historyPage);
    else if (name=="usage") pages->setCurrentWidget(usagePage);
    else return;
    if (name!="settings") archive->refresh();
    updatePanel();
}

void Panel::updatePanel() {
    const bool editing = pages->currentIndex()!=0;
    configNav->display(pages->currentWidget()==limitsPage,limitsPage->dirty() ? "•" : "");
    historyNav->display(pages->currentWidget()==historyPage,QString::number(archive->tasks().size()));
    usageNav->display(pages->currentWidget()==usagePage,"");
    const auto &live = hub.instances();
    if (!live.contains(source)) source.clear();
    auto list = hub.tasks(source);
    int capacity=0,used=0,starts=0,limit=0;
    int fullUsed=0;
    for (auto it=sources.begin();it!=sources.end();) {
        if (!it.key().isEmpty() && !live.contains(it.key())) {
            it.value()->hide();
            it.value()->deleteLater();
            it=sources.erase(it);
        } else ++it;
    }
    for (const auto &info : live) {
        fullUsed+=info.busy;
        if (source.isEmpty() || info.id==source) {
            capacity+=info.capacity;
            used+=info.busy;
            starts+=info.starts;
            limit+=info.limit;
        }
        if(!sources.contains(info.id)) {
            auto *nav = new Navigation({},"dot",true);
            nav->setObjectName("source-"+QString::number(info.pid));
            sources.insert(info.id,nav);
            sourceList->addWidget(nav);
            connect(nav,&QAbstractButton::clicked,this,[this,id=info.id]{
                source = id;
                pages->setCurrentIndex(0);
                updatePanel();
            });
        }
        auto *nav=sources[info.id];
        const auto label=clientLabel(info.clientName)+"\nPID "+QString::number(info.pid);
        if (nav->text()!=label) nav->setText(label);
        const QString glyph=info.cooldown ? "cooldown" : "dot";
        if (nav->glyph!=glyph) { nav->glyph=glyph; nav->update(); }
        nav->display(!editing && source==info.id,QString("%1/%2").arg(info.busy).arg(info.capacity));
        nav->setToolTip(clientLabel(info.clientName,info.pid)+"\n"+QString("并发占用 %1/%2，近一小时启动 %3/%4").arg(info.busy).arg(info.capacity)
            .arg(info.starts).arg(info.limit) + (info.cooldown ? QString("\n熔断冷却剩余 %1 秒").arg(info.cooldown) : QString()));
    }
    instanceCount->setText(QString::number(live.size()));
    sources[""]->display(!editing && source.isEmpty(),"");
    for (const auto &id : states) {
        auto count=id=="all" ? list.size() : std::count_if(list.cbegin(),list.cend(),[&](const Task &t){return t.state==id;});
        views[id]->display(!editing && filter==id,QString::number(count));
    }
    workload->set(used,capacity);
    rate->set(starts,limit);
    online->set(live.size());
    online->setToolTip("当前 Windows 用户已连接的全部 MCP 实例");
    workload->setToolTip("所选实例正在占用的并发槽位 / 总槽位");
    rate->setToolTip("所选实例近一小时的启动次数与上限之和，各实例独立限流");
    title->setText(captions[filter]);
    liveLabel->setText(live.isEmpty() ? "○    正在等待连接" : "●    本机实时同步");
    const QString q = search->text().trimmed();
    QSet<QString> keep;
    int index = 0;
    for(const auto &t : std::as_const(list)) {
        if (filter != "all" && t.state!=filter) continue;
        if (!q.isEmpty() && !(t.title+" "+t.cwd+" "+t.session+" "+t.id+" "+clientLabel(t.clientName,t.pid)+" "+t.toolName()+
            " "+t.settings.model+" "+t.settings.effort+" "+t.settings.accessText()+" "+t.settings.sandbox)
            .contains(q,Qt::CaseInsensitive)) continue;
        keep.insert(t.id);
        auto *row=rows.value(t.id);
        if (!row) {
            row=new TaskRow(this,t);
            rows.insert(t.id,row);
        } else row->refresh(t);
        if (rowList->indexOf(row)!=index) rowList->insertWidget(index,row);
        ++index;
    }
    for(auto it=rows.begin();it!=rows.end();) {
        if (!keep.contains(it.key())) {
            rowList->removeWidget(it.value());
            it.value()->hide();
            it.value()->deleteLater();
            it=rows.erase(it);
        } else ++it;
    }
    table->setCurrentIndex(index ? 0 : 1);
    if (!index) {
        bool waiting=live.isEmpty() && list.isEmpty();
        emptyTitle->setText(!q.isEmpty() ? "未找到匹配的任务" : waiting ? "等待 MCP 实例连接" : "暂无"+(filter=="all" ? QString() : captions[filter]+"的")+"任务");
        emptyHint->setText(!q.isEmpty() ? "尝试其他关键词，或清空搜索框。" :
            waiting ? "在 MCP 客户端中启用或重新加载 codex-cli-mcp，控制台会自动连接。" :
            filter=="all" ? "从 MCP 客户端发起 Codex 任务后，进度会显示在这里。" : "切换到全部任务，查看其他状态的记录。");
    }
    footer->setText(QString("%1 条任务   ·   %2").arg(index)
        .arg(source.isEmpty() ? QString("全部实例") : clientLabel(live[source].clientName,live[source].pid)));
    bool active=fullUsed>0;
    if (tray.icon().isNull() || tray.property("active").toBool()!=active) {
        tray.setIcon(Art::logo(active)); tray.setProperty("active",active);
    }
    tray.setToolTip(QString("Codex CLI MCP Console\n%1 个任务运行中 · %2 个实例在线").arg(fullUsed).arg(live.size()));
}

void Panel::initTray() {
    auto *menu=new QMenu(this);
    auto *showAction=menu->addAction(Art::icon("all","#465d71"),"显示控制台");
    showAction->setObjectName("showPanel");
    connect(showAction,&QAction::triggered,this,&Panel::restore);
    menu->addAction(Art::icon("history","#465d71"),"历史记录",this,[this]{showPage("history"); restore();});
    menu->addAction(Art::icon("chart","#465d71"),"用量统计",this,[this]{showPage("usage"); restore();});
    menu->addAction(Art::icon("sliders","#465d71"),"运行配置",this,[this]{showPage("settings"); restore();});
    menu->addSeparator();
    auto *quit=menu->addAction(Art::icon("exit","#465d71"),"退出控制台");
    quit->setObjectName("quitMonitor");
    connect(quit,&QAction::triggered,qApp,&QApplication::quit);
    tray.setContextMenu(menu);
    tray.setIcon(Art::logo());
    connect(&tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
        if (reason==QSystemTrayIcon::Trigger || reason==QSystemTrayIcon::DoubleClick) restore();
    });
    if (QSystemTrayIcon::isSystemTrayAvailable()) tray.show();
}

void Panel::closeEvent(QCloseEvent *event) {
    if (!hasTray()) { event->accept(); qApp->quit(); return; }
    event->ignore();
    if (logDialog) logDialog->close();
    hide();
}

void Panel::restore() {
    if (isMinimized()) showNormal(); else show();
    raise();
    activateWindow();
}

void Panel::showMessage(const QString &text) {
    toast->setText(text);
    toast->adjustSize();
    toast->move((width()+206-toast->width())/2,height()-toast->height()-48);
    toast->show(); toast->raise();
    toastTimer.start(3000);
}

void Panel::openSession(Task task) {
    const auto url = task.sessionUrl();
    if (url.isEmpty()) { showMessage("没有可打开的已保存会话"); return; }
    if (!QDesktopServices::openUrl(url))
        QMessageBox::warning(this,"打开会话","无法启动 Codex。请确认已安装客户端并关联 codex:// 链接。");
}

void Panel::logs(Task task) {
    if (logDialog) logDialog->close();
    auto *dialog = new Details(task,hub,this);
    logDialog=dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog,&Details::jump,this,&Panel::openSession);
    connect(dialog,&Details::cancel,this,&Panel::confirmCancel);
    dialog->show();
}

void Panel::confirmCancel(Task task) {
    QDialog box(logDialog && logDialog->isVisible() ? logDialog.data() : static_cast<QWidget*>(this));
    box.setWindowTitle("取消任务");
    box.setObjectName("cancelConfirm");
    box.setFixedWidth(434);
    auto *layout=new QVBoxLayout(&box);
    layout->setContentsMargins(24,24,24,22);
    layout->setSpacing(13);
    layout->addWidget(Art::label("确定取消这个任务？",18,"#182e40",QFont::DemiBold));
    auto *name=Art::label(task.title,14,"#20384c",QFont::Medium);
    name->setWordWrap(true);
    layout->addWidget(name);
    auto *body=Art::label(clientLabel(task.clientName,task.pid)+"  ·  "+task.project()+
                        "\n将终止任务及其子进程，已写入的文件会保留。",13,"#607385");
    body->setWordWrap(true);
    layout->addWidget(body);
    layout->addSpacing(6);
    auto *actions=new QHBoxLayout;
    actions->addStretch();
    auto *keep=Art::button("继续运行","","");
    keep->setDefault(true);
    auto *stop=Art::button("确认取消","","","destructive");
    stop->setObjectName("confirmStop");
    actions->addWidget(keep); actions->addWidget(stop);
    layout->addLayout(actions);
    connect(keep,&QPushButton::clicked,&box,&QDialog::reject);
    connect(stop,&QPushButton::clicked,&box,&QDialog::accept);
    if (box.exec()==QDialog::Accepted && !hub.cancel(task)) showMessage("任务已结束、已断开或正在取消");
}
