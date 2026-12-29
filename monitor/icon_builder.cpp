#include "art.h"

int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    QFile file(app.arguments().at(1));
    if (!file.open(QIODevice::WriteOnly)) return 1;
    const QList<int> sizes{16,20,24,32,40,48,64,128,256};
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint16(0) << quint16(1) << quint16(sizes.size());
    QByteArray images;
    for(int size : sizes) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!Art::emblem(size).save(&buffer, "PNG")) return 2;
        stream << quint8(size) << quint8(size) << quint16(0) << quint16(1) << quint16(32)
               << quint32(png.size()) << quint32(6 + sizes.size()*16 + images.size());
        images.append(png);
    }
    return file.write(images) == images.size() ? 0 : 3;
}
