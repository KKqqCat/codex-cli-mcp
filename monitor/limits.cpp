#include "limits.h"
#include "art.h"

namespace {
struct Field {
    QString key, title, hint, icon, unit;
    int fallback, minimum = 1, maximum = 2'000'000;
};
// Keep bounds in sync with src/config.ts. The saved document only contains overrides.
const Field fields[] = {
    {"maxConcurrency","每实例并发上限","","stack","个",3},
    {"maxStarts","每小时启动上限","按最近 60 分钟内启动的任务数计算。","clock","次",60},
    {"timeout","单任务超时","0 表示不限时长。仅对新任务生效。","timer","秒",0,0},
    {"maxChars","返回文本上限","仅限制新任务的回复，日志保留全文。","logs","字符",12000,1,1'000'000},
    {"threshold","连续失败阈值","达到后触发熔断，手动取消不算失败。","error","次",5},
    {"cooldown","熔断冷却时间","熔断后暂停接单，当前倒计时不变。","shield","秒",300}
};

bool validOverrides(const QJsonObject &overrides) {
    int known = 0;
    for (const auto &field : fields) {
        if (!overrides.contains(field.key)) continue;
        const auto value = overrides.value(field.key).toInt(-1);
        if (value < field.minimum || value > field.maximum) return false;
        ++known;
    }
    return known==overrides.size();
}

bool readLimits(const QString &path, QByteArray &bytes, QJsonObject &overrides) {
    QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) return false;
    if (!info.exists()) return true;
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly)) return false;
    bytes = file.read(8193);
    if (bytes.size()>8192 || file.error()!=QFile::NoError || bytes.startsWith("\xef\xbb\xbf")
        || !bytes.isValidUtf8()) return false;
    const auto root = QJsonDocument::fromJson(bytes).object();
    if (root.size()!=2 || root.value("version").toInt()!=1 || !root.value("overrides").isObject()) return false;
    overrides = root.value("overrides").toObject();
    return validOverrides(overrides);
}

class NumberInput final : public QSpinBox {
    // Scrolling the page must not silently change limits.
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

class QuickSlider final : public QSlider {
public:
    QuickSlider() : QSlider(Qt::Horizontal) {
        setObjectName("quickConcurrency");
        setRange(1,12);
        setFixedHeight(52);
        setAccessibleName("快捷调整每实例并发上限");
        setCursor(Qt::PointingHandCursor);
        setToolTip("快速选择 1 至 12，其他数值可在右上方直接输入");
    }
    void showValue(int number) {
        setValue(number);
        // 0 denotes differing instance defaults. Don't draw a false thumb at 1 or 12.
        if (current!=number) { current=number; update(); }
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto x = [this](int i){ return 14.0+(width()-28.0)*(i-minimum())/(maximum()-minimum()); };
        const auto line = [&](int end, QColor color) {
            p.setPen(QPen(color,5,Qt::SolidLine,Qt::RoundCap));
            p.drawLine(QPointF(x(1),16),QPointF(x(end),16));
        };
        const QColor teal(isEnabled() ? "#079583" : "#b4c6cf");
        line(maximum(),QColor("#e2eaf0"));
        if (current>1) line(qMin(current,maximum()),teal);
        for (int i=minimum(); i<=maximum(); ++i) {
            p.setPen(Qt::NoPen);
            p.setBrush(i<=current ? QColor("#8ddbcf") : QColor("#b5c7d4"));
            p.drawEllipse(QPointF(x(i),16),2.1,2.1);
            if (i==current) {
                p.setBrush(QColor(hasFocus() || underMouse() ? "#afeade" : "#d4f4ee"));
                p.drawEllipse(QPointF(x(i),16),13,13);
                p.setBrush(Qt::white);
                p.setPen(QPen(teal,3));
                p.drawEllipse(QPointF(x(i),16),7.5,7.5);
            }
            p.setPen(i==current ? teal : QColor("#647b90"));
            p.setFont(Art::font(13,i==current ? QFont::Bold : QFont::Medium));
            p.drawText(QRectF(x(i)-14,30,28,21),Qt::AlignCenter,QString::number(i));
        }
    }
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button()==Qt::LeftButton) pick(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (event->buttons() & Qt::LeftButton) pick(event);
    }
private:
    int current=0;
    void pick(QMouseEvent *event) {
        const auto n = qBound(minimum(),qRound((event->position().x()-14)*(maximum()-minimum())/(width()-28))+minimum(),maximum());
        if (n==value() && current!=n) emit valueChanged(n);
        else setValue(n);
    }
};

QFrame *rule() {
    auto *line = new QFrame;
    line->setStyleSheet("background:#e8edf2;");
    line->setFixedHeight(1);
    return line;
}
} // namespace

LimitsPage::LimitsPage(Hub &hub) : hub(hub), path(QDir(hub.configDirectory()).filePath("console-limits.json")) {
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(26,24,18,21);
    page->setSpacing(0);
    auto *header = new QHBoxLayout;
    header->setContentsMargins(0,0,8,0);
    header->setSpacing(12);
    header->addWidget(Art::label("运行配置",24,"#172c41",QFont::Bold));
    status = Art::label("",13,"#087663",QFont::Medium);
    header->addWidget(status);
    header->addStretch();
    auto *folder = Art::button("配置目录","folder","#546e85");
    folder->setToolTip(QDir::toNativeSeparators(path));
    connect(folder,&QPushButton::clicked,this,[this]{
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(this->hub.configDirectory())))
            warn("无法打开配置目录，请检查目录权限。",false);
    });
    header->addWidget(folder);
    page->addLayout(header);
    page->addSpacing(7);
    subtitle = Art::label("",14,"#475e73");
    subtitle->setWordWrap(true);
    page->addWidget(subtitle);
    auto *alert = new QHBoxLayout;
    alert->setContentsMargins(0,0,8,0);
    notice = Art::label("",13,"#9c5623",QFont::Medium);
    notice->setWordWrap(true);
    notice->setStyleSheet("color:#91541c; background:#fff1da; border-radius:7px; padding:8px 12px;");
    reload = Art::button("重新读取","resume","#536d82");
    reload->setObjectName("reloadLimits");
    reload->setToolTip("放弃未保存的修改，重新读取配置文件");
    connect(reload,&QPushButton::clicked,this,[this]{load();});
    alert->addWidget(notice,1);
    alert->addWidget(reload);
    page->addSpacing(9);
    page->addLayout(alert);
    page->addSpacing(10);

    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    auto *content = new QWidget;
    auto *cards = new QVBoxLayout(content);
    cards->setContentsMargins(0,0,8,0);
    cards->setSpacing(15);
    auto *hero = new QFrame;
    hero->setObjectName("card");
    auto *quick = new QVBoxLayout(hero);
    quick->setContentsMargins(21,19,21,16);
    quick->setSpacing(14);
    cards->addWidget(hero);
    auto *options = new QFrame;
    options->setObjectName("card");
    auto *list = new QVBoxLayout(options);
    list->setContentsMargins(21,3,21,3);
    list->setSpacing(0);
    cards->addWidget(options,1);
    for (const auto &field : fields) {
        const auto key = field.key;
        const bool primary = key=="maxConcurrency";
        auto *row = new QHBoxLayout;
        row->setSpacing(13);
        auto *glyph = new QLabel;
        const int size = primary ? 44 : 35;
        glyph->setFixedSize(size,size);
        glyph->setAlignment(Qt::AlignCenter);
        glyph->setStyleSheet(primary ? "background:#dcf8f2; border-radius:12px;" : "background:#eef4fa; border-radius:10px;");
        glyph->setPixmap(Art::icon(field.icon,primary ? "#027e6d" : "#51789a",primary ? 24 : 19).pixmap(
            primary ? QSize(24,24) : QSize(19,19),devicePixelRatioF()));
        row->addWidget(glyph);
        auto *text = new QWidget;
        auto *description = new QVBoxLayout(text);
        description->setSpacing(5);
        description->setContentsMargins(0,primary ? 0 : 13,0,primary ? 0 : 13);
        description->addWidget(Art::label(field.title,primary ? 18 : 16,"#182f45",QFont::Bold));
        auto *hint = Art::label(field.hint,14,"#475e73");
        hint->setWordWrap(true);
        description->addWidget(hint);
        row->addWidget(text,1,Qt::AlignVCenter);
        auto *source = Art::button("","","","plain");
        source->setFixedSize(86,28);
        source->setObjectName("sourceLimit-"+key);
        row->addWidget(source);
        auto *stepper = new QFrame;
        stepper->setObjectName("stepper");
        stepper->setStyleSheet(R"(
            QFrame#stepper { background:#f9fbfd; border:1px solid #d6e1eb; border-radius:9px; }
            QPushButton { border:none; padding:0; border-radius:6px; background:transparent; }
            QPushButton:hover { background:#e2f3f0; }
            QPushButton:focus { border:1px solid #18a58d; }
            QSpinBox, QLineEdit { padding:0; border:none; border-radius:4px; background:transparent;
                                  color:#19324a; selection-background-color:#138578; }
            QSpinBox:focus { background:#e2f3f0; }
        )");
        auto *number = new QHBoxLayout(stepper);
        number->setContentsMargins(3,3,3,3);
        number->setSpacing(1);
        auto *input = new NumberInput;
        input->setObjectName("limit-"+key);
        input->setAccessibleName(field.title);
        input->setToolTip(QString("%1  ·  %2 – %3 %4").arg(field.title).arg(field.minimum).arg(field.maximum).arg(field.unit));
        input->setButtonSymbols(QSpinBox::NoButtons);
        input->setAlignment(Qt::AlignCenter);
        input->setFont(Art::font(primary ? 17 : 15,QFont::DemiBold));
        input->setFixedSize(84,primary ? 34 : 30);
        auto step = [&](bool add) {
            auto *button = Art::button("",add ? "plus" : "minus","#375a70");
            button->setAccessibleName((add ? "增加" : "减少")+field.title);
            button->setFixedSize(30,30);
            button->setAutoRepeat(true);
            connect(button,&QPushButton::clicked,input,add ? &QSpinBox::stepUp : &QSpinBox::stepDown);
            return button;
        };
        auto *minus = step(false), *plus = step(true);
        number->addWidget(minus);
        number->addWidget(input);
        number->addWidget(plus);
        row->addWidget(stepper,0,Qt::AlignVCenter);
        auto *unit = Art::label(field.unit,13,"#475e73");
        unit->setFixedWidth(30);
        row->addWidget(unit);
        rows.insert(key,{input,source,minus,plus,unit});
        connect(input,&QSpinBox::valueChanged,this,[this,key,minimum=field.minimum](int value){
            // Return can emit valueChanged even on an untouched field, including "各自".
            if (value>=minimum && value!=rows.value(key).displayed) edit(key,value);
        });
        connect(source,&QPushButton::clicked,this,[this,key,input]{
            edit(key,draft.contains(key) ? QJsonValue(QJsonValue::Undefined) : QJsonValue(input->value()));
        });
        if (primary) {
            projection=hint;
            quick->addLayout(row);
            slider = new QuickSlider;
            quick->addWidget(slider);
            connect(slider,&QSlider::valueChanged,input,&QSpinBox::setValue);
        } else {
            if (list->count()) list->addWidget(rule());
            list->addLayout(row,1);
        }
    }
    area->setWidget(content);
    page->addWidget(area,1);
    page->addSpacing(18);
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(0,0,8,0);
    footer->setSpacing(10);
    inherit = Art::button("全部跟随实例","resume","#546e85");
    inherit->setObjectName("inheritLimits");
    inherit->setToolTip("清除所有自定义值，保存后恢复各实例的启动设置");
    footer->addWidget(inherit);
    footer->addStretch();
    changes = Art::label("",13,"#536e85",QFont::Medium);
    footer->addWidget(changes);
    undo = Art::button("撤销修改","","");
    undo->setObjectName("undoLimits");
    footer->addWidget(undo);
    apply = Art::button("保存并应用","check","#ffffff","primary");
    apply->setObjectName("saveLimits");
    apply->setToolTip("写入本机配置  (Ctrl+S)");
    footer->addWidget(apply);
    for (auto *button : {inherit, undo, apply}) button->setFixedHeight(37);
    page->addLayout(footer);
    connect(inherit,&QPushButton::clicked,this,[this]{draft={}; refresh(); emit draftChanged();});
    connect(undo,&QPushButton::clicked,this,[this]{draft=saved; refresh(); emit draftChanged();});
    connect(apply,&QPushButton::clicked,this,&LimitsPage::save);
    auto *shortcut = new QShortcut(QKeySequence::Save,this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut,&QShortcut::activated,apply,&QPushButton::click);
    connect(&hub,&Hub::changed,this,[this]{ if (isVisible()) refresh(); });
    auto *poll = new QTimer(this);
    connect(poll,&QTimer::timeout,this,[this]{
        if (isVisible() && !dirty() && !blocked) load(true);
    });
    poll->start(1000);
    load();
}

void LimitsPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (!dirty()) load();
    else refresh();
}

void LimitsPage::warn(const QString &message, bool block) {
    blocked = block;
    notice->setText(message);
    notice->setVisible(!message.isEmpty());
    reload->setVisible(block);
    refresh();
}

void LimitsPage::load(bool onlyIfChanged) {
    QByteArray bytes;
    QJsonObject options;
    if (!readLimits(path,bytes,options)) {
        warn("无法读取 console-limits.json。请检查格式和文件权限，再重新读取。",true);
        return;
    }
    if (onlyIfChanged && bytes==original) return;
    original = bytes;
    saved = draft = options;
    warn({},false);
    emit draftChanged();
}

void LimitsPage::save() {
    if (blocked || !dirty()) return;
    if (!validOverrides(draft)) {
        warn("配置值超出允许范围，请重新读取后调整。",true);
        return;
    }
    QByteArray current;
    QJsonObject options;
    if (!readLimits(path,current,options) || current!=original) {
        warn("文件已在外部更改或无法读取，未覆盖。重新读取将放弃当前修改。",true);
        return;
    }
    const auto data = QJsonDocument(QJsonObject{{"version",1},{"overrides",draft}}).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit()) {
        warn("保存失败，请检查配置目录的写入权限和可用空间。",false);
        return;
    }
    original = data;
    saved = draft;
    warn({},false);
    emit draftChanged();
}

void LimitsPage::edit(const QString &key, QJsonValue value) {
    if (blocked) return;
    draft.insert(key,value); // An undefined value removes just this override.
    refresh();
    emit draftChanged();
}

void LimitsPage::refresh() {
    const auto &live = hub.instances();
    int changed=0, legacy=0, failed=0, synced=0;
    qint64 busy=0, capacity=0, projected=0;
    QStringList details;
    for (const auto &instance : live) {
        busy+=instance.busy;
        capacity+=instance.capacity;
        const auto &limits=instance.limits;
        QString state;
        if (limits.isEmpty()) {
            ++legacy;
            state="旧版，需重载 MCP";
        } else if (limits.value("error").toBool()) {
            ++failed;
            state="配置读取失败，保留上次有效值";
        } else if (limits.value("overrides").isObject() && limits.value("overrides").toObject()==saved) {
            ++synced;
            state="已同步";
        } else state="等待同步";
        details << QString("%1   ·   %2   ·   并发 %3 / %4").arg(clientLabel(instance.clientName,instance.pid),state).arg(instance.busy).arg(instance.capacity);
        const int base=limits.value("base").toObject().value("maxConcurrency").toInt(instance.capacity);
        projected+=draft.value("maxConcurrency").toInt(base);
    }
    QString caption, hint;
    if (blocked) {
        caption="请检查文件";
        hint="已暂停写入。下方数值仅供参考，实际限制请查看各实例状态。";
    } else if (live.isEmpty()) {
        caption="等待实例连接";
        hint="可离线保存。跟随实例的项目暂显示默认值，连接后会显示实际启动值。";
    } else if (failed) {
        caption=QString("%1 个实例读取失败").arg(failed);
        hint="读取失败的实例仍使用上次有效配置，请检查配置文件和读取权限。";
    } else if (legacy) {
        caption=QString("%1 个实例需重载").arg(legacy);
        hint="在客户端重启旧版 MCP 后，保存的设置才会生效。旧版仅上报并发与启动上限。";
    } else {
        caption=dirty() && synced==live.size() ? QString("%1 个实例在线").arg(live.size())
            : QString("%1 / %2 已同步").arg(synced).arg(live.size());
        hint="保存后应用到同一配置目录下的所有 MCP 实例。每个实例独立计数。";
    }
    status->setText("●  "+caption);
    status->setToolTip(details.join('\n'));
    const auto style = (blocked || legacy || failed) ? "color:#975822; background:#ffefd8;" :
        live.isEmpty() || synced!=live.size() ? "color:#486887; background:#e5eef8;" :
        "color:#087767; background:#dcf6ee;";
    const QString css = QString(style)+"border-radius:8px; padding:5px 10px;";
    if (status->styleSheet()!=css) status->setStyleSheet(css);
    subtitle->setText(hint);

    for (const auto &field : fields) {
        const auto key=field.key;
        auto &row=rows[key];
        auto *input=row.input;
        QSignalBlocker quiet(input);
        const bool custom=draft.contains(key);
        if (draft.value(key)!=saved.value(key)) ++changed;
        QSet<int> bases;
        QStringList origins;
        for (const auto &instance : live) {
            int base=instance.limits.value("base").toObject().value(key).toInt(-1);
            if (base<0 && key=="maxConcurrency") base=instance.capacity;
            if (base<0 && key=="maxStarts") base=instance.limit;
            if (base>=field.minimum && base<=field.maximum) {
                bases.insert(base);
                const int actual=instance.limits.value("effective").toObject().value(key).toInt(base);
                origins << QString("%1   ·   启动值 %2   ·   当前生效 %3 %4").arg(clientLabel(instance.clientName,instance.pid)).arg(base).arg(actual).arg(field.unit);
            }
        }
        const bool mixed = !custom && bases.size()>1;
        const int reference = bases.isEmpty() ? field.fallback : *bases.cbegin();
        const int n = mixed ? field.minimum-1 : draft.value(key).toInt(reference);
        row.displayed=n;
        const int low = mixed ? field.minimum-1 : field.minimum;
        if (input->minimum()!=low || input->maximum()!=field.maximum) input->setRange(low,field.maximum);
        const QString special = mixed ? "各自" : key=="timeout" ? "不限" : "";
        if (input->specialValueText()!=special) input->setSpecialValueText(special);
        if (input->value()!=n) input->setValue(n);
        row.unit->setText(mixed || (key=="timeout" && n==0) ? "" : field.unit);
        input->setEnabled(!blocked);
        row.minus->setEnabled(!blocked && n>field.minimum);
        row.plus->setEnabled(!blocked && n<field.maximum);
        row.source->setEnabled(!blocked && !mixed);
        row.source->setText(custom ? "自定义  ↶" : bases.isEmpty() ? "默认参考" : "跟随实例");
        const QString buttonStyle = custom ?
            "QPushButton {background:#e1f6f1; color:#087867;} QPushButton:hover {background:#c6efe6;}" :
            "QPushButton {color:#4d657b;}";
        if (row.source->styleSheet()!=buttonStyle) row.source->setStyleSheet(buttonStyle);
        origins.prepend(custom ? "点击恢复跟随各实例的启动值" : mixed ?
            "启动值不同。输入数值可统一设置。" : "点击将当前数值设为所有实例的固定值");
        row.source->setToolTip(origins.join('\n'));
        if (key=="maxConcurrency") {
            QSignalBlocker mute(slider);
            static_cast<QuickSlider*>(slider)->showValue(n);
            slider->setEnabled(!blocked);
            QString line;
            if (live.isEmpty()) line="拖动滑块或直接输入数值，降低上限不会中断已有任务。";
            else {
                line=QString("运行中 %1 个任务   ·   合计上限 %2").arg(busy).arg(capacity);
                if (projected!=capacity && !blocked)
                    line+=QString(" → %1").arg(projected);
                if (projected<capacity || busy>capacity) line+="   ·   已有任务继续运行";
            }
            projection->setText(line);
        }
    }
    inherit->setEnabled(!blocked && !draft.isEmpty());
    undo->setEnabled(!blocked && dirty());
    apply->setEnabled(!blocked && dirty());
    changes->setText(changed ? QString("%1 项待保存").arg(changed) : blocked ? "未写入" :
        saved.isEmpty() ? "无待保存修改" : QString("已保存 %1 项自定义").arg(saved.size()));
}
