#include "quota.h"
#include "art.h"
#include <windows.h>
#include <algorithm>

namespace {
// Keep the leading number visible even on a narrow high-DPI display.
class ResetText final : public QLabel {
public:
    ResetText() {
        setFont(Art::font(12));
        setStyleSheet("color:#647b90;background:transparent;");
        setTextFormat(Qt::PlainText);
        setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    }
    void setCountdown(const QString &text) {
        full=text;
        updateText();
    }
private:
    QString full;
    void resizeEvent(QResizeEvent *e) override {
        QLabel::resizeEvent(e);
        updateText();
    }
    void updateText() {
        auto text=full;
        if (fontMetrics().horizontalAdvance(text)>width()) {
            text.remove(' ');
            if (fontMetrics().horizontalAdvance(text)>width())
                text.replace("小时","h").replace("分钟","m").replace("天","d").replace("分","m");
        }
        setText(fontMetrics().elidedText(text,Qt::ElideRight,width()));
    }
};

}

QuotaSnapshot QuotaData::parseSnapshot(const QByteArray &line) {
    const auto obj=QJsonDocument::fromJson(line).object();
    const auto payload=obj["payload"].toObject();
    if (obj["type"]!="event_msg" || payload["type"]!="token_count") return {};
    const auto limits=payload["rate_limits"].toObject();
    if (limits.isEmpty()) return {};
    // Feature-specific buckets (e.g. review) must never replace the general allowance.
    const auto key=limits.value("limit_id");
    if (!key.isUndefined() && !key.isNull() && !key.isString()) return {};
    const auto id=key.toString();
    if (!id.isEmpty() && id!="codex") return {};
    const auto dt=QDateTime::fromString(obj["timestamp"].toString(),Qt::ISODateWithMs);
    if (!dt.isValid() || dt.toMSecsSinceEpoch()>QDateTime::currentMSecsSinceEpoch()+60000) return {};
    QuotaSnapshot s;
    s.time=dt.toMSecsSinceEpoch();
    static const QRegularExpression planId("^[A-Za-z0-9_-]{1,32}$");
    const auto plan=limits["plan_type"].toString();
    if (planId.match(plan).hasMatch()) s.plan=plan;
    for (const auto key : {"primary","secondary"}) {
        const auto w=limits[key].toObject();
        const int minutes=w["window_minutes"].toInt();
        const double used=w["used_percent"].toDouble(-1);
        const auto expiry=w.value("resets_at");
        const auto reset=expiry.isUndefined() || expiry.isNull() ? 0 : expiry.toInteger(-1);
        if (minutes<=0 || used<0 || used>100 || reset<0 || reset>253402300799LL) continue;
        if (!s.windows.isEmpty() && s.windows.first().minutes==minutes) continue;
        s.windows.append({minutes,used,reset});
    }
    if (s.windows.isEmpty() && s.plan.isEmpty()) return {};
    std::sort(s.windows.begin(),s.windows.end(),[](auto &a,auto &b){return a.minutes<b.minutes;});
    return s;
}

namespace {
QuotaSnapshot readTail(const QString &path, qint64 size) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    // Read backwards. Preserve records crossing a block boundary, not oversized tool output.
    constexpr qint64 block=64*1024, maxBytes=2*1024*1024;
    const auto floor=qMax<qint64>(0,size-maxBytes);
    QByteArray carry;
    while (size>floor) {
        const auto count=qMin(block,size-floor);
        size-=count;
        if (!file.seek(size)) break;
        auto data=file.read(count);
        if (data.size()!=count) break;
        data.append(carry);
        const auto first=size ? data.indexOf('\n') : -1;
        auto end=data.lastIndexOf('\n');
        QuotaSnapshot best;
        while (end>first) {
            const auto start=end ? data.lastIndexOf('\n',end-1)+1 : 0;
            const auto len=end-start;
            if (len>0 && len<block) {
                const auto view=QByteArrayView(data).sliced(start,len);
                if (view.first(qMin<qsizetype>(256,len)).contains("\"token_count\"")) {
                    auto candidate=QuotaData::parseSnapshot(view.toByteArray());
                    if (candidate.time>best.time) best=candidate;
                }
            }
            end=start-1;
        }
        if (best.time) return best;
        carry=first>=0 && first<block ? data.left(first+1) : QByteArray{};
    }
    return {};
}

// Check each component before descending. In particular, do not hydrate
// online-only placeholders or traverse a junction to a network location.
DWORD localAttributes(const QString &path) {
    const auto native=QDir::toNativeSeparators(path);
    const auto attrs=GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    return (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) ? 0 : attrs;
}
}

bool QuotaData::localDirectory(const QString &path) {
    const auto clean=QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (clean.size()<3 || !clean[0].isLetter() || clean.mid(1,2)!=":/") return false;
    const auto root=QDir::toNativeSeparators(clean.left(3));
    const auto drive=GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16()));
    if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK) return false;
    QString component=clean.left(2);
    for (const auto &part:clean.mid(3).split('/',Qt::SkipEmptyParts)) {
        component+="/"+part;
        if (!(localAttributes(component)&FILE_ATTRIBUTE_DIRECTORY)) return false;
    }
    return true;
}

bool QuotaData::regularFile(const QString &path,bool allowMissing) {
    const auto native=QDir::toNativeSeparators(path);
    const auto attrs=GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (attrs==INVALID_FILE_ATTRIBUTES) return allowMissing && GetLastError()==ERROR_FILE_NOT_FOUND;
    return !(attrs&(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
}

QList<QFileInfo> QuotaData::rollouts(const QString &home,int limit,qint64 modifiedSince) {
    if (home.isEmpty() || limit<=0) return {};
    const auto root=QDir::cleanPath(QDir::fromNativeSeparators(home)+"/sessions");
    if (!localDirectory(root)) return {};
    // A resumed session can be appended under its original creation date.
    const auto newest=[](const QFileInfo &a,const QFileInfo &b){
        if (a.lastModified()!=b.lastModified()) return a.lastModified()>b.lastModified();
        return a.filePath()<b.filePath();
    };
    QList<QFileInfo> candidates;
    QStringList paths{root};
    int entries=100000, directories=4096;
    while (!paths.isEmpty() && entries>0 && directories-- > 0) {
        QDirIterator it(paths.takeLast(),QDir::AllEntries|QDir::NoDotAndDotDot|QDir::System);
        QStringList children;
        while (entries>0 && it.hasNext()) {
            --entries;
            const auto path=it.next();
            const auto attrs=localAttributes(path);
            if (!attrs) continue;
            if (attrs&FILE_ATTRIBUTE_DIRECTORY) {
                if (children.size()<4096) children.append(path);
                continue;
            }
            if (!it.fileName().startsWith("rollout-") || !it.fileName().endsWith(".jsonl")) continue;
            const auto info=it.fileInfo();
            if (info.size()<=0 || info.lastModified().toMSecsSinceEpoch()<modifiedSince) continue;
            candidates.append(info);
            if (candidates.size()>=2*limit) {
                std::nth_element(candidates.begin(),candidates.begin()+limit,candidates.end(),newest);
                candidates.resize(limit);
            }
        }
        children.sort();
        paths.append(children);
    }
    std::sort(candidates.begin(),candidates.end(),newest);
    if (candidates.size()>limit) candidates.resize(limit);
    return candidates;
}

QuotaSnapshot LocalQuota::scan(const QString &home) {
    const auto candidates=QuotaData::rollouts(home,48);
    QHash<QString,Entry> current;
    QuotaSnapshot best;
    for (const auto &file:candidates) {
        const auto path=file.filePath();
        auto entry=recent.value(path);
        const auto modified=file.lastModified().toMSecsSinceEpoch();
        if (entry.size!=file.size() || entry.modified!=modified) {
            const auto value=readTail(path,file.size());
            // An append can be partial or contain only large tool outputs.
            if (value.time || file.size()<=entry.size) entry.latest=value;
            entry.size=file.size();
            entry.modified=modified;
        }
        if (entry.latest.time>best.time) best=entry.latest;
        current.insert(path,entry);
    }
    recent.swap(current);
    return best;
}

QString QuotaSnapshot::planLabel() const {
    if (plan.isEmpty()) return time ? "套餐未报告" : "Codex 额度";
    if (plan.compare("prolite",Qt::CaseInsensitive)==0) return "PRO LITE";
    return plan.toUpper().replace('_',' ').replace('-',' ');
}

QString QuotaWindow::label() const {
    if (minutes==10080) return "周额度";
    if (minutes%1440==0) return QString::number(minutes/1440)+" 天额度";
    if (minutes%60==0) return QString::number(minutes/60)+" 小时额度";
    return QString::number(minutes)+" 分钟额度";
}

QString QuotaWindow::remaining(qint64 now) const {
    if (expired(now)) return "等待更新";
    const auto pct=100-used;
    if (pct>0 && pct<0.01) return "<0.01%";
    if (pct>99.99 && pct<100) return ">99.99%";
    auto value=QString::number(pct,'f',2);
    while (value.endsWith('0')) value.chop(1);
    if (value.endsWith('.')) value.chop(1);
    return value+"%";
}

QString QuotaWindow::countdown(qint64 now) const {
    if (!reset) return "重置时间未报告";
    if (expired(now)) return "已过重置时间";
    const auto minutesLeft=(reset-now+59)/60;
    const auto hours=minutesLeft/60;
    if (hours>=24) return QString("%1 天 %2 小时后重置").arg(hours/24).arg(hours%24);
    if (hours) return QString("%1 小时 %2 分后重置").arg(hours).arg(minutesLeft%60);
    return QString("%1 分钟后重置").arg(minutesLeft);
}

QuotaBar::QuotaBar() {
    setObjectName("quotaBar");
    setFixedHeight(81);
    auto *layout=new QHBoxLayout(this);
    layout->setContentsMargins(21,12,21,12);
    layout->setSpacing(20);
    auto *source=new QVBoxLayout;
    source->setSpacing(4);
    plan=Art::label("",13,"#275279",QFont::Bold);
    plan->setObjectName("quotaPlan");
    plan->setStyleSheet("background:#e8f0fb; color:#315d97; border-radius:6px; padding:3px 9px;");
    plan->setMaximumWidth(146);
    source->addWidget(plan,0,Qt::AlignLeft);
    stamp=Art::label("",12,"#647b90");
    stamp->setObjectName("quotaTimestamp");
    source->addWidget(stamp);
    layout->addLayout(source);
    auto *divider=new QFrame;
    divider->setFixedSize(1,40);
    divider->setStyleSheet("background:#e6ecf2;");
    layout->addWidget(divider);
    empty=Art::label("等待本地会话记录额度信息",13,"#657b90");
    layout->addWidget(empty,1);
    for (int i=0;i<2;++i) {
        Meter m;
        m.area=new QWidget;
        auto *meter=new QVBoxLayout(m.area);
        meter->setContentsMargins(0,3,0,6);
        meter->setSpacing(7);
        auto *line=new QHBoxLayout;
        line->setSpacing(7);
        m.name=Art::label("",13,"#405971",QFont::Medium);
        m.value=Art::label("",18,"#087765",QFont::DemiBold);
        m.reset=new ResetText;
        line->addWidget(m.name);
        line->addWidget(m.value);
        line->addWidget(m.reset,1);
        meter->addLayout(line);
        m.progress=new QProgressBar;
        m.progress->setFixedHeight(7);
        m.progress->setTextVisible(false);
        m.progress->setRange(0,10000);
        meter->addWidget(m.progress);
        layout->addWidget(m.area,1);
        meters.append(m);
    }
    display({});
    worker.setMaxThreadCount(1);
    connect(&timer,&QTimer::timeout,this,&QuotaBar::refresh);
}

QuotaBar::~QuotaBar() { worker.waitForDone(); }

void QuotaBar::showEvent(QShowEvent *) {
    refresh();
    timer.start(10000);
}

void QuotaBar::hideEvent(QHideEvent *) { timer.stop(); }

void QuotaBar::refresh() {
    if (pending) return;
    pending=true;
    const auto home=qEnvironmentVariable("CODEX_HOME",QDir::homePath()+"/.codex");
    worker.start([this,home]{
        const auto snapshot=reader.scan(home);
        QMetaObject::invokeMethod(this,[this,snapshot]{
            pending=false;
            display(snapshot);
        },Qt::QueuedConnection);
    });
}

void QuotaBar::display(const QuotaSnapshot &snapshot) {
    const auto now=QDateTime::currentSecsSinceEpoch();
    const auto stampTime=QDateTime::fromMSecsSinceEpoch(snapshot.time);
    plan->setText(snapshot.planLabel());
    stamp->setText(snapshot.time ? stampTime.toString("MM/dd HH:mm")+" 记录" : "仅本地读取");
    setToolTip(snapshot.time ? "最近的本地 Codex 记录  "+stampTime.toString("yyyy-MM-dd HH:mm:ss")+
               "\n套餐标识  "+(snapshot.plan.isEmpty() ? "未报告" : snapshot.plan)+
               "\n账户额度由所有会话共享，可能滞后于实际使用。" : "未发现可用的本地 Codex 额度记录");
    empty->setVisible(snapshot.windows.isEmpty());
    for (int i=0;i<meters.size();++i) {
        const auto &m=meters.at(i);
        m.area->setVisible(i<snapshot.windows.size());
        if (i>=snapshot.windows.size()) continue;
        const auto &w=snapshot.windows.at(i);
        m.area->setObjectName("window"+QString::number(w.minutes));
        m.name->setText(w.label()+(w.expired(now) ? "" : "剩余"));
        m.value->setText(w.remaining(now));
        static_cast<ResetText*>(m.reset)->setCountdown(w.countdown(now));
        const QString ink=w.expired(now)?"#6c8093":w.used>=90?"#c44550":w.used>=75?"#ae6512":
                          w.minutes==10080?"#078575":"#476fc8";
        m.value->setStyleSheet("background:transparent;color:"+ink);
        m.progress->setStyleSheet("QProgressBar{border:none;border-radius:3px;background:#e9eff4;}"
                                  "QProgressBar::chunk{border-radius:3px;background:"+ink+";}");
        m.progress->setValue(w.expired(now)?0:qRound((100-w.used)*100));
        m.progress->setAccessibleName(m.name->text()+" "+m.value->text());
        m.area->setToolTip(w.reset ? "重置时间  "+QDateTime::fromSecsSinceEpoch(w.reset).toString("yyyy-MM-dd HH:mm:ss")+
                          (w.expired(now) ? "\n等待新的本地记录，暂不显示剩余额度。" : "") : "重置时间未报告");
    }
}
