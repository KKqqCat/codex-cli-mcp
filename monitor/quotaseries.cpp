#include "quotaseries.h"

namespace {
constexpr qint64 day=86400000, block=8*1024*1024, lineLimit=64*1024;
constexpr int maxFiles=2048, maxSamples=48000;
constexpr auto indexName="quota-series-v1.json";

// The index stores only opaque path identifiers, byte offsets and numerical
// quota events. In particular it never stores session names or raw JSONL.
QString fileId(const QString &path) {
    return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(),QCryptographicHash::Sha256).toHex());
}

QJsonArray encode(const QuotaSnapshot &sample) {
    QJsonArray out{sample.time,sample.plan};
    for (const auto &w:sample.windows) {
        out.append(w.minutes);
        out.append(w.used);
        out.append(w.reset);
    }
    return out;
}

QuotaSnapshot decode(const QJsonArray &a) {
    if (a.size()!=5 && a.size()!=8) return {};
    const auto time=a.at(0).toInteger();
    if (time<=0 || time>QDateTime::currentMSecsSinceEpoch()+60000) return {};
    const auto plan=a.at(1).toString();
    static const QRegularExpression validPlan("^[A-Za-z0-9_-]{0,32}$");
    if (!validPlan.match(plan).hasMatch()) return {};
    QuotaSnapshot s{plan,time,{}};
    for (int i=2;i<a.size();i+=3) {
        const int minutes=a.at(i).toInt();
        const double used=a.at(i+1).toDouble(-1);
        const auto reset=a.at(i+2).toInteger(-1);
        if (minutes<=0 || used<0 || used>100 || reset<0 || reset>253402300799LL) return {};
        s.windows.append({minutes,used,reset});
    }
    return s;
}
}

void QuotaSeries::setCacheDirectory(const QString &path) {
    const auto value=path.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (directory==value) return;
    directory=value;
    homeId.clear();
}

void QuotaSeries::insert(QuotaSnapshot s) {
    // Windows expired at observation time carry stale usage. A historical
    // window which expired *since* the observation is still a valid point.
    s.windows.removeIf([&](const QuotaWindow &w){return w.expired(s.time/1000);});
    if (s.windows.isEmpty()) return;
    const auto prior=samples.constFind(s.time);
    if (prior!=samples.cend() && prior->windows.size()>=s.windows.size()) return;
    samples.insert(s.time,std::move(s));
    if (samples.size()>maxSamples) samples.erase(samples.begin());
}

void QuotaSeries::load(qint64 cutoff) {
    if (directory.isEmpty()) return;
    if (!QuotaData::localDirectory(directory)) {error=true; return;}
    const auto path=QDir(directory).filePath(indexName);
    if (!QuotaData::regularFile(path)) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {error=true; return;}
    // A damaged cache can always be rebuilt from the read-only rollouts.
    constexpr auto bound=12*1024*1024;
    if (file.size()>bound) return;
    const auto obj=QJsonDocument::fromJson(file.read(bound)).object();
    if (obj.value("version").toInt()!=1 || obj.value("home")!=homeId ||
        !obj.value("points").isArray() || !obj.value("ranges").isArray()) return;
    const auto points=obj.value("points").toArray(), ranges=obj.value("ranges").toArray();
    if (points.size()>maxSamples || ranges.size()>maxFiles) return;
    for (const auto &value:points) {
        auto s=decode(value.toArray());
        if (!s.time) {samples.clear(); return;}
        if (s.time>=cutoff) insert(std::move(s)); else dirty=true;
    }
    for (const auto &value:ranges) {
        const auto a=value.toArray();
        if (a.size()!=5 || a.at(0).toString().size()!=64) continue;
        const Cursor c{a.at(1).toInteger(),a.at(2).toInteger(),a.at(3).toInteger(-1),a.at(4).toInteger(-1)};
        if (c.low>=0 && c.high>=c.low) cursors.insert(a.at(0).toString(),c);
    }
}

void QuotaSeries::save() {
    if (!dirty || directory.isEmpty()) return;
    // Avoid rewriting the entire history for every 180 ms backfill slice.
    if (more && lastSave.isValid() && lastSave.elapsed()<3000) return;
    lastSave.start();
    if (!QuotaData::localDirectory(directory)) {error=true; return;}
    const auto path=QDir(directory).filePath(indexName);
    if (!QuotaData::regularFile(path,true)) {error=true; return;}
    QJsonArray ranges,points;
    for (auto it=cursors.cbegin();it!=cursors.cend();++it)
        ranges.append(QJsonArray{it.key(),it->birth,it->modified,it->low,it->high});
    for (const auto &sample:std::as_const(samples)) points.append(encode(sample));
    const QJsonObject obj{{"version",1},{"home",homeId},{"points",points},{"ranges",ranges}};
    const auto bytes=QJsonDocument(obj).toJson(QJsonDocument::Compact);
    QSaveFile out(path);
    error=!out.open(QIODevice::WriteOnly) || out.write(bytes)!=bytes.size() || !out.commit();
    dirty=error;
}

bool QuotaSeries::read(const QString &path,qint64 low,qint64 high,qint64 cutoff) {
    // A sample belongs to the byte range containing its newline. Overlap only
    // one maximum-size line so even a split append or a split UTF-8 character
    // needs no raw text retained across calls.
    const auto base=qMax<qint64>(0,low-lineLimit);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(base)) return false;
    const auto data=file.read(high-base);
    if (data.size()!=high-base) return false;
    qsizetype start=0;
    while (start<data.size()) {
        const auto end=data.indexOf('\n',start);
        if (end<0) break;
        if (end>=low-base && end>start && end-start<lineLimit) {
            const auto line=QByteArrayView(data).sliced(start,end-start);
            if (line.first(qMin<qsizetype>(256,line.size())).contains("\"token_count\"")) {
                auto s=QuotaData::parseSnapshot(line.toByteArray());
                if (s.time>=cutoff) insert(std::move(s));
            }
        }
        start=end+1;
    }
    return true;
}

QList<QuotaSnapshot> QuotaSeries::scan(const QString &home,qint64 sinceMs) {
    more=false;
    if (home.isEmpty()) return {};
    const auto root=QDir::cleanPath(QDir::fromNativeSeparators(home));
    const auto id=fileId(root);
    const auto cutoff=QDateTime::currentMSecsSinceEpoch()-30*day;
    if (id!=homeId) {
        samples.clear();
        cursors.clear();
        error=dirty=false;
        homeId=id;
        lastSave.invalidate();
        load(cutoff);
    }
    while (!samples.isEmpty() && samples.firstKey()<cutoff) {
        samples.erase(samples.begin());
        dirty=true;
    }
    const auto files=QuotaData::rollouts(root,maxFiles,cutoff-day);
    QSet<QString> live;
    qint64 left=96*1024*1024;
    int opens=256;
    QElapsedTimer elapsed;
    elapsed.start();
    // Prioritize the latest samples from each new file and new appends.
    // Only then walk backwards through larger sessions.
    for (int pass=0;pass<2;++pass) {
        for (const auto &info:files) {
            const auto path=info.filePath(), key=fileId(path);
            live.insert(key);
            const auto size=info.size(), modified=info.lastModified().toMSecsSinceEpoch();
            const auto birth=info.birthTime().toMSecsSinceEpoch();
            auto c=cursors.value(key);
            if (!c.high || c.birth!=birth || size<c.high || (size==c.high && modified!=c.modified))
                c={birth,modified,size,size};
            if (pass==0 && size==c.high && c.low!=size) continue;
            while (c.low || c.high<size) {
                if (left<=0 || opens<=0 || elapsed.elapsed()>=150) {more=true; break;}
                const bool append=size>c.high;
                const auto chunk=qMin<qint64>(left,pass==0 ? 1024*1024 : block);
                const auto low=append ? c.high : qMax<qint64>(0,c.low-chunk);
                const auto high=append ? c.high+qMin(size-c.high,chunk) : c.low;
                left-=high-low;
                --opens;
                if (!read(path,low,high,cutoff)) break;
                if (append) c.high=high; else c.low=low;
                c.modified=modified;
                cursors.insert(key,c);
                dirty=true;
                if (pass==0) break;
            }
        }
    }
    for (auto it=cursors.begin();it!=cursors.end();) {
        if (live.contains(it.key())) ++it;
        else { it=cursors.erase(it); dirty=true; }
    }
    save();
    QList<QuotaSnapshot> result;
    result.reserve(samples.size());
    for (auto it=std::as_const(samples).lowerBound(sinceMs); it!=samples.cend(); ++it)
        result.append(it.value());
    return result;
}
