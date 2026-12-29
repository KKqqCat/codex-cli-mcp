#pragma once
#include "art.h"
#include <functional>

inline QWidget *rangeButtons(const QList<int> &days, int selected, const QString &prefix,
                             std::function<void(int)> callback) {
    auto *frame = new QFrame;
    frame->setObjectName("dateRange");
    frame->setFixedHeight(38);
    frame->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    frame->setStyleSheet(R"(
        QFrame#dateRange { background:#ffffff; border:1px solid #dae4ec; border-radius:10px; }
        QFrame#dateRange QPushButton { color:#475f75; background:transparent;
            border:1px solid transparent; border-radius:7px; padding:0 12px; }
        QFrame#dateRange QPushButton:hover { background:#edf4f8; }
        QFrame#dateRange QPushButton:checked { color:#076f62; background:#dcf5ef; }
        QFrame#dateRange QPushButton:focus { border-color:#55b9aa; }
    )");
    auto *line = new QHBoxLayout(frame);
    line->setContentsMargins(3,3,3,3);
    line->setSpacing(2);
    auto *group = new QButtonGroup(frame);
    for (int d : days) {
        auto *button = Art::button(d==0 ? "全部" : d==1 ? "今天" : QString("近 %1 天").arg(d),"","");
        button->setObjectName(prefix+QString::number(d));
        button->setCheckable(true);
        button->setChecked(selected==d);
        button->setFixedHeight(30);
        group->addButton(button,d);
        line->addWidget(button);
    }
    QObject::connect(group,&QButtonGroup::idClicked,frame,std::move(callback));
    return frame;
}
