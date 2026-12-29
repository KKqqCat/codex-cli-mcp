#include "art.h"
#include <QSvgRenderer>

namespace Art {
void configureTextRendering() {
#ifdef Q_OS_WIN
    // Choose the engine before QApplication loads the Windows platform plugin.
    // DirectWrite can still produce RGB fringes with NoSubpixelAntialias.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM","windows:fontengine=freetype");
#endif
}

QString tokens(qint64 count) {
    static const QLocale locale(QLocale::English,QLocale::UnitedStates);
    return count<0 ? QString("—") : locale.toString(count);
}

QFont font(int px, QFont::Weight weight, bool mono) {
    QFont f;
    f.setFamilies(mono ? QStringList{"Cascadia Mono","Consolas","Microsoft YaHei UI"} :
                         QStringList{"Segoe UI Variable Text","Segoe UI","Microsoft YaHei UI","Microsoft YaHei"});
    f.setPixelSize(px);
    f.setWeight(weight);
    f.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    return f;
}

QImage emblem(int side, bool active) {
    QImage out(side, side, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(side/64., side/64.);
    QLinearGradient g(7,0,46,64);
    g.setColorAt(0, QColor("#62f1d5"));
    g.setColorAt(1, QColor("#20c8ab"));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawRoundedRect(QRectF(1,1,62,62),17,17);
    p.setPen(QPen(QColor("#0a2932"), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPolyline(QPolygonF{{15,21},{26,31},{15,41}});
    p.drawPolyline(QPolygonF{{32,39},{37,39},{41,28},{45,39},{50,39}});
    if(active) {
        p.setPen(QPen(QColor("#11293a"), 3));
        p.setBrush(QColor("#ffe183"));
        p.drawEllipse(QPointF(54,10),8,8);
    }
    return out;
}
QIcon logo(bool active) {
    QIcon i;
    for(int s : {16,20,24,32,40,48,64,96,128,256})
        i.addPixmap(QPixmap::fromImage(emblem(s,active)));
    return i;
}

QIcon icon(const QString &name, const QString &color, int size) {
    static const QHash<QString, QString> paths = {
        {"all","M3 4h7v7H3z M14 4h7v7h-7z M3 15h7v6H3z M14 15h7v6h-7z"},
        {"pulse","M2 12h4l3-8 5 16 3-8h5"},
        {"sliders","M3 6h4m5 0h9M3 12h11m5 0h2M3 18h4m5 0h9 M12 6a2.5 2.5 0 1 1-5 0 2.5 2.5 0 1 1 5 0 M19 12a2.5 2.5 0 1 1-5 0 2.5 2.5 0 1 1 5 0 M12 18a2.5 2.5 0 1 1-5 0 2.5 2.5 0 1 1 5 0"},
        {"timer","M20 13a8 8 0 1 1-16 0 8 8 0 1 1 16 0 M10 2h4 M18 7l2-2 M12 13l3-4"},
        {"shield","M12 2 3.5 5v6c0 5 4.5 9 8.5 11 4-2 8.5-6 8.5-11V5z M8.5 12l2.5 2.5 5-5"},
        {"minus","M5 12h14"},
        {"plus","M5 12h14M12 5v14"},
        {"check","M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0 M7.5 12l3 3 6-6"},
        {"error","M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0 M12 6.8v6.6 M12 17v.1"},
        {"cancel","M19 5a10 10 0 1 1-14 14A10 10 0 1 1 19 5 M5 5l14 14"},
        {"search","M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0 M15 15l6 6"},
        {"pin","M14 3l7 7 M15 4l-6 5-5 1 10 10 1-5 5-6 M9 15l-6 6"},
        {"server","M3 4h18v6H3z M3 14h18v6H3z M7 7h1 M7 17h1"},
        {"terminal","M4 5l7 7-7 7 M13 19h7"},
        {"resume","M8 4L3 9l5 5 M3 9h11a6 6 0 0 1 0 12h-3"},
        {"fork","M7 7a2 2 0 1 0 0-4 2 2 0 0 0 0 4 M7 7v10 M7 21a2 2 0 1 0 0-4 2 2 0 0 0 0 4 M17 8a2 2 0 1 0 0-4 2 2 0 0 0 0 4 M17 8q0 6-5 6t-5 3"},
        {"review","M14 21H5V3h10l4 4v2 M8 8h6 M8 12h2 M19.5 15a3.5 3.5 0 1 1-7 0 3.5 3.5 0 1 1 7 0 M18.5 17.5L22 21"},
        {"open","M14 4h6v6 M20 4L9 15 M10 5H4v15h15v-6"},
        {"logs","M5 3h10l4 4v14H5z M14 3v5h5 M9 12h6 M9 16h6"},
        {"stop","M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0 M9 9h6v6H9z"},
        {"folder","M3 6V4h7l2 3h9v12H3z M3 10h18"},
        {"clock","M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0 M12 6v6l4 2"},
        {"history","M3 5v5h5 M3.5 9.5A9 9 0 1 1 4 16 M12 7v5l3 2"},
        {"chart","M3 3v18h18 M7 16v-5 M12 16V5 M17 16V9"},
        {"refresh","M3 10a9 9 0 0 1 15-5l3 3 M21 3v5h-5 M21 14a9 9 0 0 1-15 5l-3-3 M3 21v-5h5"},
        {"chevron","M6 9l6 6 6-6"},
        {"copy","M8 8h12v13H8z M4 16V3h11"},
        {"up","M4 13l8-8 8 8 M12 5v15"},
        {"follow","M5 9l7 7 7-7 M5 3l7 7 7-7 M4 21h16"},
        {"close","M6 6l12 12 M6 18L18 6"},
        {"exit","M10 4H4v16h6 M9 12h12l-5-5 M21 12l-5 5"},
        {"stack","M2 8l10-5 10 5-10 5z M2 12l10 5 10-5 M2 16l10 5 10-5"},
        {"signal","M4 19v-3 M9 19v-7 M14 19V8 M19 19V4"}
    };
    static QHash<QString,QIcon> cache;
    const QString key = name+color+QString::number(size);
    if (cache.contains(key)) return cache[key];
    const auto svg = QString("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='1.8' stroke-linejoin='round' stroke-linecap='round'><path d='%2'/></svg>").arg(color,paths.value(name));
    QSvgRenderer renderer(svg.toUtf8());
    QIcon result;
    for(int dpr : {1,2,3}) {
        QPixmap pix(size*dpr,size*dpr);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        renderer.render(&p);
        p.end();
        pix.setDevicePixelRatio(dpr);
        result.addPixmap(pix);
    }
    cache.insert(key,result);
    return result;
}

QComboBox *combo() {
    class Selector final : public QComboBox {
        void paintEvent(QPaintEvent *e) override {
            QComboBox::paintEvent(e);
            QPainter p(this);
            Art::icon("chevron","#506f8d",16).paint(&p,width()-22,(height()-16)/2,16,16);
        }
    };
    auto *box=new Selector;
    box->setCursor(Qt::PointingHandCursor);
    return box;
}

QLabel *label(const QString &text, int size, const QString &color, QFont::Weight weight) {
    auto *l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setFont(font(size,weight));
    l->setStyleSheet("color:"+color+"; background: transparent;");
    return l;
}
QPushButton *button(const QString &title, const QString &symbol, const QString &color, const QString &style) {
    auto *btn = new QPushButton(title);
    btn->setProperty("kind",style);
    btn->setFont(font(13,QFont::Medium));
    btn->setCursor(Qt::PointingHandCursor);
    if (!symbol.isEmpty()) {
        btn->setIcon(icon(symbol,color,16));
        btn->setIconSize({16,16});
    }
    btn->setFixedHeight(32);
    btn->setAutoDefault(false);
    return btn;
}

QString styleSheet() {
    return R"(
QMainWindow, QDialog, QWidget#canvas { background: #F5F7FA; color: #172639; }
QFrame#card { background: #FFFFFF; border: 1px solid #DFE6EC; border-radius: 15px; }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }
QScrollBar::handle:vertical { min-height: 32px; background: #c8d3de; border-radius: 2px; }
QScrollBar::handle:vertical:hover { background: #8798aa; }
QScrollBar::sub-line:vertical, QScrollBar::add-line:vertical { height:0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
QPushButton { color: #42576B; background: white; border: 1px solid #d8e1e9; border-radius: 7px; padding: 0 11px; }
QPushButton:hover { background: #EDF3F6; border-color:#bacbd9; }
QPushButton:pressed { background: #E2E9F0; }
QPushButton:focus { border: 1px solid #1cb9a3; }
QPushButton:disabled { color:#98A8B5; border-color: transparent; background: transparent; }
QPushButton[kind="session"] { background: #E4F7F3; border-color: transparent; color:#087765; padding:0 9px; }
QPushButton[kind="session"]:hover { background:#C9F0E7; }
QPushButton[kind="session"]:disabled { background: transparent; color:#8593a4; }
QPushButton[kind="danger"] { color:#C44550; background:transparent; border:1px solid transparent; padding:0 5px; }
QPushButton[kind="danger"]:hover { background:#FDEBED; border-color:#FBD3D8; }
QPushButton[kind="plain"] { padding:0 6px; color:#445A70; background:transparent; border-color:transparent; }
QPushButton[kind="plain"]:hover { background: #E8EEF4; }
QPushButton[kind="soft"]:checked { background:#DDF5EF; color:#0b786b; border-color:#a6e6d8; }
QPushButton[kind="primary"] { color:white; background:#087E70; border-color: transparent; }
QPushButton[kind="primary"]:hover { background:#05665A; }
QPushButton[kind="primary"]:disabled { color: #f5fffd; background:#86bbb5; }
QPushButton[kind="destructive"] { color:white; background:#C6404B; border-color: transparent; }
QPushButton[kind="destructive"]:hover { background:#AD2433; }
QLineEdit { background:white; color:#162b3d; border:1px solid #dce3eb; border-radius:9px; padding:0 10px; selection-background-color:#138578; }
QLineEdit:focus { border:1px solid #18A58D; }
QToolTip { background:#172738; border:0; color:white; padding:5px 8px; }
QMenu { background:#fff; color:#1A3346; padding:5px; border:1px solid #DCE3EA; }
QMenu::item { padding:9px 28px 9px 10px; border-radius:5px; }
QMenu::item:selected { background:#E7F6F3; }
QMenu::separator { height:1px; background:#E1E8EE; margin:4px; }
QCheckBox { color:#475D72; }
)";
}
}
