#include "clientfilter.h"
#include "art.h"

QComboBox *filterBox(const QString &id, const QString &label, int width) {
    auto *box=Art::combo();
    box->setObjectName(id);
    box->setAccessibleName(label);
    box->setCursor(Qt::PointingHandCursor);
    box->setFont(Art::font(13,QFont::Medium));
    box->setFixedSize(width,38);
    box->setStyleSheet(R"(
        QComboBox { background:white; color:#29465f; padding:0 10px; border:1px solid #dce3eb; border-radius:9px; }
        QComboBox:focus { border-color:#17a690; }
        QComboBox::drop-down { width:26px; border:none; }
        QComboBox QAbstractItemView { background:white; color:#28445e; border:1px solid #dce3eb;
            outline:0; selection-background-color:#e0f6ef; selection-color:#087665; }
        QComboBox QAbstractItemView::item { min-height:29px; padding:0 8px; }
    )");
    return box;
}

QComboBox *clientFilter(const QString &id) {
    auto *box=filterBox(id,"按调用来源筛选",154);
    box->addItem("全部来源","");
    box->setToolTip("按调用来源筛选");
    QObject::connect(box,&QComboBox::currentTextChanged,box,[box](const QString &text){
        box->setToolTip("按调用来源筛选  ·  "+text);
    });
    return box;
}

static QString clientKey(const Task &task) {
    return task.clientName.isEmpty() ? QString("?") : task.clientName.toCaseFolded();
}

bool matchesClient(const Task &task, const QString &key) {
    return key.isEmpty() || key==clientKey(task);
}

void updateClientFilter(QComboBox *box, const QList<Task> &tasks) {
    QMap<QString,QString> labels;
    for (const auto &task:tasks)
        labels.insert(clientKey(task),clientLabel(task.clientName));
    const auto selected=box->currentData().toString();
    // Keep an active filter even when its last task ages out of the archive.
    if (!selected.isEmpty() && !labels.contains(selected)) labels.insert(selected,box->currentText());
    const auto unknown=labels.take("?");
    const QSignalBlocker quiet(box);
    int pos=1;
    auto put=[&](const QString &key, const QString &label) {
        if (pos==box->count()) box->addItem(label,key);
        else if (box->itemData(pos)!=key || box->itemText(pos)!=label) {
            box->setItemText(pos,label);
            box->setItemData(pos,key);
        }
        box->setItemData(pos,label,Qt::ToolTipRole);
        ++pos;
    };
    for (auto it=labels.cbegin();it!=labels.cend();++it) put(it.key(),it.value());
    if (!unknown.isEmpty()) put("?",unknown);
    while (box->count()>pos) box->removeItem(box->count()-1);
    box->setCurrentIndex(qMax(0,box->findData(selected)));
    box->setToolTip("按调用来源筛选  ·  "+box->currentText());
}
