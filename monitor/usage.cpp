#include "usage.h"
#include "clientfilter.h"
#include "art.h"
#include "rangebuttons.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
QString brief(qint64 number) {
    if (number<10000) return Art::tokens(number);
    for (auto [scale,unit]:{std::pair{1e9,"B"}, {1e6,"M"}, {1e3,"K"}}) {
        if (number>=scale) {
            auto n=QString::number(number/scale,'f',number>=scale*100 ? 1 : 2);
            while (n.endsWith('0')) n.chop(1);
            if (n.endsWith('.')) n.chop(1);
            return n+unit;
        }
    }
    return Art::tokens(number);
}

QString percent(qint64 n, qint64 total) {
    return total>0 ? QString::number(100.0*n/total,'f',1)+"%" : "—";
}
void add(qint64 &sum, qint64 n) {
    if (n<0) return;
    if (sum<0) sum=0;
    sum+=qMin(n,std::numeric_limits<qint64>::max()-sum);
}

constexpr auto teal="#078c7b";
constexpr auto blue="#426ed2";
constexpr auto ink="#172f46";
constexpr auto muted="#546b81";

QFrame *card() {
    auto *frame=new QFrame;
    frame->setObjectName("card");
    return frame;
}
void rule(QHBoxLayout *box) {
    auto *line=new QFrame;
    line->setFixedSize(1,44);
    line->setStyleSheet("background:#e2e9ef;");
    box->addWidget(line);
}

struct Plot {
    QRectF graph;
    int days;
    Plot(QWidget *w,int d):graph(48,12,w->width()-62,w->height()-39),days(d){}
    void draw(QPainter &p,QDate first,qint64 top,bool quota) const {
        p.setFont(Art::font(11,QFont::Medium));
        for (int i=0; i<=4; ++i) {
            const auto y=graph.bottom()-graph.height()*i/4;
            p.setPen(QPen(QColor("#e5ecf2"),1,i ? Qt::DashLine : Qt::SolidLine));
            p.drawLine(QPointF(graph.left(),y),QPointF(graph.right(),y));
            p.setPen(QColor(muted));
            const auto value=quota ? QString::number(25*i)+"%" : brief(qRound64(double(top)*.25*i));
            p.drawText(QRectF(0,y-10,graph.left()-8,20),Qt::AlignVCenter|Qt::AlignRight,value);
        }
        const int labels=days==1?5:days==7?7:6;
        for (int i=0;i<labels;++i) {
            int d=qRound(double(days-1)*i/(labels-1));
            const double pos=days==1 ? i/4.0 : (d+.5)/days;
            const auto text=days==1 ? QString("%1:00").arg(i*6,2,10,QChar('0')) : first.addDays(d).toString("M/d");
            const auto x=qBound(22.,graph.left()+pos*graph.width(),graph.right()-7);
            p.drawText(QRectF(x-22,graph.bottom()+5,44,21),Qt::AlignCenter,text);
        }
    }
};
void emptyText(QPainter &p,const QRect &rect,const QString &text) {
    p.setPen(QColor("#647c90"));
    p.setFont(Art::font(13));
    p.drawText(rect,Qt::AlignCenter|Qt::TextWordWrap,text);
}
}

UsageStats summarize(const QList<Task> &tasks,QDate today,int days,const QString &clientKey) {
    UsageStats s;
    s.days=days;
    s.first=today.addDays(1-days);
    s.periods.resize(days==1?24:days);
    QMap<QString,UsageGroup> projects,models,tools;
    for (const auto &t:tasks) {
        if (!matchesClient(t,clientKey)) continue;
        const auto stamp=QDateTime::fromMSecsSinceEpoch(t.started);
        if (t.state=="running" || stamp.date()<s.first || stamp.date()>today) continue;
        ++s.count;
        if (t.state=="completed") ++s.completed;
        if (t.state=="failed") ++s.failed;
        if (t.state=="cancelled") ++s.cancelled;
        const auto &u=t.tokens;
        s.inputCount+=u.input>=0;
        s.outputCount+=u.output>=0;
        s.reasoningCount+=u.reasoning>=0;
        add(s.sums.input,u.input);
        add(s.sums.output,u.output);
        add(s.sums.reasoning,u.reasoning);
        if (u.cached>=0 && u.input>=u.cached) {
            ++s.paired;
            add(s.pairedInput,u.input);
            add(s.uncached,u.input-u.cached);
            add(s.sums.cached,u.cached);
        }
        if (u.total<0) continue;
        ++s.known;
        add(s.sums.total,u.total);
        auto group=[&](UsageGroup &g,const QString &name,const QString &detail={}){
            ++g.count;
            g.name=name;
            g.detail=detail;
            add(g.total,u.total);
        };
        const auto pos=days==1 ? stamp.time().hour() : s.first.daysTo(stamp.date());
        group(s.periods[pos],days==1?stamp.toString("M/d HH:00"):stamp.toString("yyyy/M/d"));
        group(projects[t.cwd.toCaseFolded()],t.project(),QDir::toNativeSeparators(t.cwd));
        group(models[t.settings.model],t.settings.model.isEmpty()?"未记录模型":t.settings.model);
        group(tools[t.tool],t.toolName());
    }
    auto ranked=[](const auto &map) {
        auto list=map.values();
        std::stable_sort(list.begin(),list.end(),[](const UsageGroup &a,const UsageGroup &b){return a.total>b.total;});
        return list;
    };
    s.projects=ranked(projects);
    s.models=ranked(models);
    s.tools=ranked(tools);
    return s;
}

class VolumeChart final : public QWidget {
public:
    UsageStats data;
    int focus=-1;
    VolumeChart() {
        setObjectName("tokenTrend");
        setMouseTracking(true);
        setMinimumHeight(148);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!data.known) return emptyText(p,rect(),"此时段暂无可用的任务 Token 记录");
        qint64 peak=1;
        for (const auto &d:data.periods) peak=qMax(peak,d.total);
        const auto unit=std::pow(10.,std::floor(std::log10(peak/4.)));
        const auto top=qMax<qint64>(4,qRound64(std::ceil(peak/(4.*unit))*4*unit));
        const Plot plot(this,data.days);
        plot.draw(p,data.first,top,false);
        const auto &g=plot.graph;
        const auto step=g.width()/data.periods.size();
        for (int i=0;i<data.periods.size();++i) {
            const auto &d=data.periods[i];
            if (!d.total) continue;
            const auto h=qMax(2.,g.height()*d.total/top);
            const auto w=qMin(28.,step*.58);
            const auto x=g.left()+step*(i+.5)-w*.5;
            p.setPen(Qt::NoPen);
            QLinearGradient color(0,g.bottom()-h,0,g.bottom());
            color.setColorAt(0,QColor(i==focus ? "#056859" : "#0aa893"));
            color.setColorAt(1,QColor("#66cfc0"));
            p.setBrush(color);
            const auto radius=std::min({4.,w/2,h/2});
            p.drawRoundedRect(QRectF(x,g.bottom()-h,w,h),radius,radius);
            p.drawRect(QRectF(x,g.bottom()-radius,w,radius));
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        auto pos=e->position();
        const Plot plot(this,data.days);
        int i=plot.graph.contains(pos)?int((pos.x()-plot.graph.left())*data.periods.size()/plot.graph.width()):-1;
        if (i>=data.periods.size()) i=-1;
        if (i==focus) return;
        focus=i;
        update();
        if (i<0 || !data.periods.at(i).count) {QToolTip::hideText(); return;}
        const auto &d=data.periods.at(i);
        QToolTip::showText(e->globalPosition().toPoint(),
            QString("%1\n%2 个任务   ·   %3 Token").arg(d.name).arg(d.count).arg(Art::tokens(d.total)),this);
    }
    void leaveEvent(QEvent *) override { focus=-1; update(); }
};

struct Sample {
    qint64 time;
    double percent;
    QString plan;
    qint64 reset;
    bool gap;
};
class BalanceChart final : public QWidget {
public:
    QList<Sample> points,highs;
    QList<int> dates;
    int days=7, focus=-1;
    QDate first;
    qint64 from=0,to=0;
    bool loading=false;
    BalanceChart() { setMouseTracking(true); setMinimumHeight(148); setObjectName("quotaTrend"); }
    QPointF coordinate(const Plot &plot, const Sample &pt) const {
        return {plot.graph.left()+plot.graph.width()*(pt.time-from)/qMax<qint64>(1,to-from),
                plot.graph.bottom()-plot.graph.height()*pt.percent/100};
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (points.isEmpty()) return emptyText(p,rect(),loading?"正在读取本地额度记录…":"此时段没有本地额度快照");
        p.setRenderHint(QPainter::Antialiasing);
        const Plot plot(this,days);
        plot.draw(p,first,100,true);
        // A 30-day plot provides only a few pixels for an entire five-hour
        // window. Draw the observed daily range instead of merging resets.
        if (!highs.isEmpty()) {
            for (int i=0;i<points.size();++i) {
                const auto x=plot.graph.left()+plot.graph.width()*(dates.at(i)+.5)/days;
                const auto low=coordinate(plot,points.at(i)).y(),high=coordinate(plot,highs.at(i)).y();
                p.setPen(QPen(QColor(i==focus?"#4a72db":"#a4baf4"),5,Qt::SolidLine,Qt::RoundCap));
                p.drawLine(QPointF(x,low),QPointF(x,high));
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(blue));
                p.drawEllipse(QPointF(x,low),2.6,2.6);
                p.drawEllipse(QPointF(x,high),2.6,2.6);
            }
            return;
        }
        QLinearGradient fill(0,plot.graph.top(),0,plot.graph.bottom());
        fill.setColorAt(0,QColor(74,112,218,47));
        fill.setColorAt(1,QColor(74,112,218,3));
        // A step changes only at an observed timestamp. Never draw across resets or gaps.
        for (int i=0; i<points.size();) {
            const auto a=coordinate(plot,points.at(i));
            auto last=a;
            QPainterPath path(a);
            ++i;
            while (i<points.size() && !points.at(i).gap) {
                const auto b=coordinate(plot,points.at(i++));
                path.lineTo(b.x(),last.y());
                path.lineTo(b);
                last=b;
            }
            auto area=path;
            area.lineTo(last.x(),plot.graph.bottom());
            area.lineTo(a.x(),plot.graph.bottom());
            area.closeSubpath();
            p.fillPath(area,fill);
            p.setPen(QPen(QColor(blue),2.1,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(blue));
            p.drawEllipse(a,2.5,2.5);
            p.drawEllipse(last,2.5,2.5);
        }
        const auto active=coordinate(plot,points.at(focus>=0 && focus<points.size()?focus:points.size()-1));
        if (focus>=0) {
            p.setPen(QPen(QColor("#87a3df"),1,Qt::DashLine));
            p.drawLine(QPointF(active.x(),plot.graph.top()),QPointF(active.x(),plot.graph.bottom()));
        }
        p.setPen(QPen(Qt::white,1.7));
        p.setBrush(QColor(blue));
        p.drawEllipse(active,4.5,4.5);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (points.isEmpty()) return;
        const Plot plot(this,days);
        if (!highs.isEmpty()) {
            const auto pos=(e->position().x()-plot.graph.left())/plot.graph.width();
            const int i=dates.indexOf(qFloor(pos*days));
            if (i==focus) return;
            focus=i;
            update();
            if (i<0) {QToolTip::hideText(); return;}
            const auto describe=[](const Sample &pt) {
                return QString("%1%   ·   %2   %3").arg(pt.percent,0,'f',2)
                    .arg(QDateTime::fromMSecsSinceEpoch(pt.time).toString("HH:mm"),pt.plan);
            };
            const auto day=first.addDays(dates.at(i)).toString("yyyy/MM/dd");
            QToolTip::showText(e->globalPosition().toPoint(),day+"   ·   当日剩余额度快照\n最高 "+
                describe(highs.at(i))+"\n最低 "+describe(points.at(i)),this);
            return;
        }
        const auto time=from+(to-from)*((e->position().x()-plot.graph.left())/plot.graph.width());
        const auto it=std::lower_bound(points.cbegin(),points.cend(),time,
            [](const Sample &s,double t){return s.time<t;});
        int i=int(it-points.cbegin());
        if (i>0 && (i==points.size() || time-points.at(i-1).time<points.at(i).time-time)) --i;
        if (std::abs(coordinate(plot,points.at(i)).x()-e->position().x())>22) i=-1;
        if (focus==i) return;
        focus=i;
        update();
        if (i<0) { QToolTip::hideText(); return; }
        const auto &s=points.at(i);
        auto text=QDateTime::fromMSecsSinceEpoch(s.time).toString("MM/dd HH:mm:ss")+"   "+s.plan+
            QString("\n剩余 %1%").arg(s.percent,0,'f',2);
        if (s.reset) text+="   ·   "+QDateTime::fromSecsSinceEpoch(s.reset).toString("MM/dd HH:mm")+" 重置";
        QToolTip::showText(e->globalPosition().toPoint(),text,this);
    }
    void leaveEvent(QEvent *) override { focus=-1; update(); }
};

class Distribution final : public QWidget {
public:
    explicit Distribution(bool ring):donut(ring) {
        setMinimumHeight(146);
        setMouseTracking(true);
    }
    void set(QList<UsageGroup> groups,qint64 sum) {
        data=std::move(groups);
        total=sum;
        if (donut && data.size()>5) {
            UsageGroup rest{"其他",""};
            while(data.size()>4) {
                auto group=data.takeLast();
                add(rest.total,group.total);
                rest.count+=group.count;
            }
            data.append(rest);
        }
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (data.isEmpty() || total<=0) return emptyText(p,rect(),"暂无可统计的 Token");
        static const QColor colors[]{"#138f81","#527ce1","#e5a144","#8770cf","#90acbf"};
        const auto n=qMin<qsizetype>(5,data.size());
        const int diameter=std::min({122,height()-24,width()/3});
        int x=0;
        if (donut) {
            QRectF ring(9,(height()-diameter)*.5,diameter,diameter);
            double start=90;
            for (int i=0;i<n;++i) {
                const auto angle=data.at(i).total*360./total;
                p.setPen(QPen(colors[i],diameter*.138,Qt::SolidLine,Qt::FlatCap));
                p.drawArc(ring,qRound(start*16),-qRound(qMax(0.,angle-(n==1?0:qMin(angle*.1,2.0)))*16));
                start-=angle;
            }
            p.setPen(QColor(ink));
            p.setFont(Art::font(diameter>100?18:15,QFont::Bold));
            p.drawText(ring.translated(0,-9),Qt::AlignCenter,brief(total));
            p.setPen(QColor(muted));
            p.setFont(Art::font(12));
            p.drawText(ring.translated(0,11),Qt::AlignCenter,"Token");
            x=diameter+32;
        }
        const int rowH=qMin(34,height()/int(n)), startY=(height()-rowH*int(n))/2;
        for (int i=0;i<n;++i) {
            const int cy=startY+i*rowH+rowH/2;
            const auto &d=data.at(i);
            p.setPen(Qt::NoPen);
            if (donut) {
                p.setBrush(colors[i]);
                p.drawEllipse(QPointF(x+4,cy),4.2,4.2);
            } else {
                p.setFont(Art::font(12,QFont::DemiBold));
                p.setPen(QColor("#7790a5"));
                p.drawText(QRect(0,cy-11,14,22),Qt::AlignCenter,QString::number(i+1));
            }
            const auto bar=qMax(0,(width()-106)/2);
            const int left=x+(donut?15:23);
            const int space=(donut ? width()-left-57 : bar-left-3);
            p.setPen(QColor(ink));
            p.setFont(Art::font(13,QFont::Medium));
            p.drawText(QRect(left,cy-12,space,24),Qt::AlignVCenter,p.fontMetrics().elidedText(d.name,Qt::ElideRight,space));
            if (!donut) {
                const auto length=width()-81-bar;
                p.setPen(Qt::NoPen);
                p.setBrush(QColor("#eaf1f4"));
                p.drawRoundedRect(QRectF(bar,cy-4,length,8),4,4);
                p.setBrush(QColor(i?"#54bdb0":teal));
                p.drawRoundedRect(QRectF(bar,cy-4,length*double(d.total)/data.constFirst().total,8),4,4);
            }
            p.setFont(Art::font(13,QFont::DemiBold));
            p.setPen(QColor(ink));
            p.drawText(QRect(width()-74,cy-12,74,24),Qt::AlignVCenter|Qt::AlignRight,
                donut?percent(d.total,total):brief(d.total));
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        const int n=qMin(5,int(data.size()));
        if (!n) return;
        const int h=qMin(34,height()/n), y=e->position().toPoint().y()-(height()-h*n)/2;
        int i=y<0 || y>=h*n ? -1 : y/h;
        const int diameter=std::min({122,height()-24,width()/3});
        if (donut && e->position().x()<diameter+32) {
            const auto delta=e->position()-QPointF(9+diameter*.5,height()*.5);
            i=-1;
            if (total>0 && std::abs(std::hypot(delta.x(),delta.y())-.5*diameter)<=diameter*.075) {
                auto fraction=std::atan2(delta.x(),-delta.y())/(2.*std::numbers::pi);
                if (fraction<0) fraction+=1;
                for (int j=0;j<n;++j) {
                    fraction-=double(data.at(j).total)/total;
                    if (fraction<=0) { i=j; break; }
                }
            }
        }
        if (i<0) { QToolTip::hideText(); return; }
        const auto &d=data.at(i);
        const auto text=QString("%1\n%2 个任务   ·   %3 Token   ·   占 %4\n平均每任务 %5 Token")
            .arg(d.detail.isEmpty()?d.name:d.detail).arg(d.count).arg(Art::tokens(d.total),percent(d.total,total),
            Art::tokens(d.total/qMax(1,d.count)));
        QToolTip::showText(e->globalPosition().toPoint(),Qt::convertFromPlainText(text),this);
    }
private:
    bool donut;
    QList<UsageGroup> data;
    qint64 total=0;
};

UsagePage::UsagePage(const QString &directory) {
    reader.setCacheDirectory(directory);
    worker.setMaxThreadCount(1);
    auto *layout=new QVBoxLayout(this);
    layout->setContentsMargins(26,24,17,20);
    layout->setSpacing(0);
    auto *header=new QHBoxLayout;
    header->setContentsMargins(0,0,9,0);
    header->setSpacing(10);
    header->addWidget(Art::label("用量统计",24,ink,QFont::Bold));
    header->addStretch();
    client=clientFilter("usageClient");
    header->addWidget(client);
    connect(client,&QComboBox::currentIndexChanged,this,[this]{renderData();});
    header->addWidget(rangeButtons({1,7,30},days,"usageDays-",[this](int period){days=period; renderData();}));
    auto *refresh=Art::button("","refresh",muted);
    refresh->setObjectName("refreshUsage");
    refresh->setFixedSize(38,38);
    refresh->setToolTip("重新读取本地任务与额度快照");
    refresh->setAccessibleName("刷新本地记录");
    header->addWidget(refresh);
    connect(refresh,&QPushButton::clicked,this,[this]{ emit refreshRequested(); scan(); });
    layout->addLayout(header);
    subtitle=Art::label("",13,muted);
    subtitle->setContentsMargins(0,5,0,15);
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    auto *scroll=new QScrollArea;
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    auto *content=new QWidget;
    auto *body=new QVBoxLayout(content);
    body->setContentsMargins(0,0,9,0);
    body->setSpacing(13);
    auto *overview=card();
    auto *metrics=new QHBoxLayout(overview);
    metrics->setContentsMargins(18,14,18,14);
    metrics->setSpacing(16);
    const QStringList captions{"任务数","总 Token","平均每任务","输入缓存命中率"};
    const QStringList glyphs{"stack","pulse","signal","copy"};
    for (int i=0;i<4;++i) {
        if (i) rule(metrics);
        auto *col=new QVBoxLayout;
        col->setSpacing(3);
        auto *title=new QHBoxLayout;
        title->setSpacing(6);
        auto *glyph=new QLabel;
        glyph->setPixmap(Art::icon(glyphs[i],i==1?teal:muted,16).pixmap(QSize(16,16),devicePixelRatioF()));
        title->addWidget(glyph);
        title->addWidget(Art::label(captions[i],13,muted,QFont::Medium));
        title->addStretch();
        col->addLayout(title);
        auto *v=Art::label("—",23,i==1?teal:ink,QFont::Bold);
        v->setObjectName("usageMetric-"+QString::number(i));
        values<<v;
        col->addWidget(v);
        auto *note=Art::label("",12,muted);
        notes<<note;
        col->addWidget(note);
        metrics->addLayout(col,1);
    }
    body->addWidget(overview);
    auto *plots=new QHBoxLayout;
    plots->setSpacing(13);
    auto *foot=new QHBoxLayout;
    foot->setSpacing(13);
    auto pane=[](QHBoxLayout *outer,const QString &caption,QWidget *widget,QWidget *right=nullptr,QLabel *note=nullptr){
        auto *frame=card();
        auto *box=new QVBoxLayout(frame);
        box->setContentsMargins(18,14,18,12);
        box->setSpacing(7);
        auto *line=new QHBoxLayout;
        auto *head=Art::label(caption,16,ink,QFont::Bold);
        head->setMinimumHeight(30);
        line->addWidget(head);
        line->addStretch();
        if (right) line->addWidget(right);
        box->addLayout(line);
        box->addWidget(widget,1);
        if (note) {
            note->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            box->addWidget(note);
        }
        outer->addWidget(frame,1);
    };
    bars=new VolumeChart;
    tokenCaption=Art::label("",12,muted);
    auto *barTag=Art::label("●  Token",12,teal,QFont::Medium);
    pane(plots,"Token 趋势",bars,barTag,tokenCaption);
    windows=Art::combo();
    windows->setObjectName("quotaWindow");
    windows->setToolTip("切换本地记录中出现的额度窗口");
    windows->setFont(Art::font(13,QFont::Medium));
    windows->setFixedHeight(30);
    windows->setMinimumWidth(118);
    windows->setAccessibleName("额度窗口");
    windows->setStyleSheet("QComboBox { background:#edf3ff; color:#305cad; border:0; border-radius:7px; padding-left:10px; }"
        "QComboBox::drop-down { border:none; width:23px; } QComboBox QAbstractItemView {background:white;selection-background-color:#dcf5ef;selection-color:#095e56;}");
    curve=new BalanceChart;
    quotaCaption=Art::label("",12,muted);
    quotaCaption->setObjectName("usageQuotaCaption");
    pane(plots,"账户剩余额度",curve,windows,quotaCaption);
    connect(windows,&QComboBox::currentIndexChanged,this,&UsagePage::renderQuota);
    body->addLayout(plots,6);

    auto *details=card();
    auto *columns=new QHBoxLayout(details);
    columns->setContentsMargins(18,12,18,12);
    columns->setSpacing(13);
    for (const auto &text:QStringList{"总输入","其中缓存命中","未缓存输入","总输出","其中推理"}) {
        auto *col=new QVBoxLayout;
        col->setSpacing(3);
        col->addWidget(Art::label(text,13,muted));
        auto *v=Art::label("—",16,ink,QFont::DemiBold);
        v->setObjectName("usageBreakdown-"+QString::number(breakdown.size()));
        breakdown<<v;
        col->addWidget(v);
        columns->addLayout(col,1);
    }
    body->addWidget(details);
    projects=new Distribution(false);
    auto *unit=Art::label("TOP 5  /  Token",12,muted,QFont::Medium);
    pane(foot,"项目用量排行",projects,unit);
    share=new Distribution(true);
    auto *tabs=new QWidget;
    auto *choices=new QHBoxLayout(tabs);
    choices->setContentsMargins(0,0,0,0);
    choices->setSpacing(4);
    models=Art::button("模型","","");
    tools=Art::button("调用方式","","");
    models->setObjectName("byModel");
    tools->setObjectName("byTool");
    auto *group=new QButtonGroup(this);
    for (auto *b:{models,tools}) {
        b->setCheckable(true);
        b->setFixedHeight(29);
        choices->addWidget(b);
        group->addButton(b);
        connect(b,&QPushButton::clicked,this,&UsagePage::renderShare);
    }
    models->setChecked(true);
    pane(foot,"Token 分布",share,tabs);
    body->addLayout(foot,5);
    scroll->setWidget(content);
    layout->addWidget(scroll,1);
    connect(&timer,&QTimer::timeout,this,&UsagePage::scan);
    timer.setInterval(15000);
}

UsagePage::~UsagePage() { worker.waitForDone(); }

void UsagePage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    renderData();
    timer.start();
    scan();
}
void UsagePage::hideEvent(QHideEvent *event) {
    timer.stop();
    QWidget::hideEvent(event);
}

void UsagePage::setTasks(const QList<Task> &items) {
    tasks=items;
    updateClientFilter(client,tasks);
    if (isVisible()) renderData();
}

void UsagePage::scan() {
    if (loading || !isVisible()) return;
    loading=true;
    if (samples.isEmpty()) renderQuota();
    const auto since=QDate::currentDate().addDays(-29).startOfDay().toMSecsSinceEpoch();
    const auto home=qEnvironmentVariable("CODEX_HOME",QDir::homePath()+"/.codex");
    worker.start([this,since,home]{
        auto data=reader.scan(home,since);
        const bool pending=reader.pending(),failed=reader.cacheError();
        QMetaObject::invokeMethod(this,[this,pending,failed,data=std::move(data)] {
            loading=false;
            cacheError=failed;
            more=pending;
            samples=data;
            if (!isVisible()) return;
            renderData();
            if (more) QTimer::singleShot(180,this,&UsagePage::scan);
        },Qt::QueuedConnection);
    });
}

void UsagePage::renderShare() {
    share->set(models->isChecked()?stats.models:stats.tools,stats.sums.total);
}

void UsagePage::renderData() {
    const auto today=QDate::currentDate();
    stats=summarize(tasks,today,days,client->currentData().toString());
    const auto &s=stats;
    subtitle->setText("任务和 Token 按来源与本地开始时间汇总。额度曲线始终显示整个账户的快照。");
    const auto sum=s.sums.total;
    const auto avg=s.known ? sum/s.known+(sum%s.known*2>=s.known) : -1;
    const auto complete=s.completed+s.failed;
    values[0]->setText(Art::tokens(s.count));
    notes[0]->setText(complete?QString("成功率 %1").arg(percent(s.completed,complete)):"成功率 —");
    values[0]->setToolTip(QString("已完成 %1   ·   失败 %2   ·   取消 %3   ·   结果未知 %4\n成功率只计算明确成功或失败的任务。")
        .arg(s.completed).arg(s.failed).arg(s.cancelled).arg(s.count-complete-s.cancelled));
    values[1]->setText(brief(sum));
    values[1]->setToolTip(Art::tokens(sum)+" Token");
    notes[1]->setText(QString("%1 / %2 有记录").arg(s.known).arg(s.count));
    values[2]->setText(brief(avg));
    values[2]->setToolTip(Art::tokens(avg)+" Token");
    notes[2]->setText("仅计有用量的任务");
    values[3]->setText(percent(s.sums.cached,s.pairedInput));
    notes[3]->setText(QString("%1 个任务有明细").arg(s.paired));
    const qint64 counts[]{s.sums.input,s.sums.cached,s.uncached,s.sums.output,s.sums.reasoning};
    const int covered[]{s.inputCount,s.paired,s.paired,s.outputCount,s.reasoningCount};
    for (int i=0;i<5;++i) {
        auto *v=breakdown[i];
        const auto n=counts[i];
        const auto full=Art::tokens(n);
        const bool partial=covered[i] && covered[i]<s.count;
        v->setText((full.size()>12?brief(n):full)+(partial?" *":""));
        v->setToolTip(QString("%1 Token   ·   %2 / %3 个任务有记录\n星号表示部分任务缺少该项。缓存包含在输入中，推理包含在输出中。")
                      .arg(full).arg(covered[i]).arg(s.count));
    }
    bars->data=s;
    bars->focus=-1;
    bars->update();
    auto label=QString(days==1?"按小时汇总":"按天汇总");
    if (s.count>s.known) label+=QString("   ·   %1 个任务缺少总量").arg(s.count-s.known);
    else if (s.known) label+="   ·   悬停查看明细";
    tokenCaption->setText(label);
    projects->set(s.projects,sum);
    renderShare();
    QMap<int,QString> choices;
    const auto first=s.first.startOfDay().toMSecsSinceEpoch();
    for (const auto &sample:std::as_const(samples)) if (sample.time>=first)
        for (const auto &w:sample.windows) choices[w.minutes]=w.label();
    {
        QSignalBlocker quiet(windows);
        const auto selected=windows->currentData().toInt();
        windows->clear();
        for (auto it=choices.cbegin(); it!=choices.cend(); ++it) windows->addItem(it.value(),it.key());
        if (!choices.isEmpty()) windows->setCurrentIndex(windows->findData(choices.contains(selected)?selected:
            choices.contains(10080)?10080:choices.lastKey()));
        windows->setVisible(!choices.isEmpty());
    }
    renderQuota();
}

void UsagePage::renderQuota() {
    const auto minutes=windows->currentData().toInt();
    const auto now=QDateTime::currentMSecsSinceEpoch();
    curve->points.clear();
    curve->dates.clear();
    curve->highs.clear();
    curve->first=stats.first;
    curve->days=days;
    curve->focus=-1;
    curve->loading=loading || more;
    curve->from=stats.first.startOfDay().toMSecsSinceEpoch();
    curve->to=stats.first.addDays(days).startOfDay().toMSecsSinceEpoch();
    QuotaWindow last;
    bool missing=false;
    for (const auto &sample:std::as_const(samples)) {
        if (sample.time<curve->from || sample.time>now) continue;
        const auto it=std::find_if(sample.windows.cbegin(),sample.windows.cend(),
            [minutes](const auto &w){return w.minutes==minutes;});
        if (it==sample.windows.cend()) { missing=true; continue; }
        const auto remaining=100-it->used;
        if (days==30 && minutes<1440) {
            const auto day=stats.first.daysTo(QDateTime::fromMSecsSinceEpoch(sample.time).date());
            const Sample pt{sample.time,remaining,sample.planLabel(),it->reset,true};
            if (curve->dates.isEmpty() || curve->dates.constLast()!=day) {
                curve->dates.append(int(day));
                curve->points.append(pt);
                curve->highs.append(pt);
            } else {
                if (remaining<curve->points.constLast().percent) curve->points.last()=pt;
                if (remaining>curve->highs.constLast().percent) curve->highs.last()=pt;
            }
            continue;
        }
        bool gap=true;
        if (!curve->points.isEmpty()) {
            const auto &prev=curve->points.constLast();
            gap=missing || sample.planLabel()!=prev.plan || sample.time-prev.time>6*3600000LL ||
                 qAbs(prev.reset-it->reset)>60 || (prev.reset && prev.reset*1000<=sample.time) ||
                 remaining>prev.percent;
        }
        curve->points.append({sample.time,remaining,sample.planLabel(),it->reset,gap});
        last=*it;
        missing=false;
    }
    curve->update();
    auto text=QString("仅展示有记录的时间点");
    if (!curve->highs.isEmpty()) text="每日快照范围   ·   最低至最高剩余额度";
    else if (!curve->points.isEmpty()) {
        const auto &point=curve->points.constLast();
        text=QString("%1   ·   %2   ·   %3").arg(point.plan,last.remaining(now/1000),
            QDateTime::fromMSecsSinceEpoch(point.time).toString("MM/dd HH:mm"));
    }
    if (more) text+="   ·   读取中";
    if (cacheError) text+="   ·   缓存不可写";
    quotaCaption->setText(text);
    quotaCaption->setToolTip(text+"\n本地记录可能滞后。不同套餐、重置与长时间间隔之间不连线。");
}
