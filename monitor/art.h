#pragma once
#include <QtWidgets>

namespace Art {
void configureTextRendering();
QString tokens(qint64 count);
QFont font(int pixels, QFont::Weight weight = QFont::Normal, bool mono = false);
QImage emblem(int side, bool active = false);
QIcon logo(bool active = false);
QIcon icon(const QString &name, const QString &color, int side = 18);
QComboBox *combo();
QLabel *label(const QString &text, int size, const QString &color, QFont::Weight weight = QFont::Normal);
QPushButton *button(const QString &title, const QString &symbol, const QString &color, const QString &style = "soft");
QString styleSheet();
}
