#pragma once
#include "hub.h"
#include <QComboBox>

QComboBox *filterBox(const QString &id, const QString &label, int width);
QComboBox *clientFilter(const QString &id);
void updateClientFilter(QComboBox *box, const QList<Task> &tasks);
bool matchesClient(const Task &task, const QString &key);
