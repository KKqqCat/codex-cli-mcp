#include "panel.h"
#include "art.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("Codex Monitor");
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    app.setFont(Art::font(13));
    app.setWindowIcon(Art::logo());
    app.setStyleSheet(Art::styleSheet());
    auto dir = qEnvironmentVariable("CODEX_MONITOR_DIR");
    if (dir.isEmpty()) dir = qEnvironmentVariable("LOCALAPPDATA",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)) + "/CodexCliMcp";
    Hub hub(dir);
    const auto result = hub.start();
    if (result == Hub::Raised) return 0;
    if (result == Hub::Failed) {
        QMessageBox::critical(nullptr, "Codex Monitor", hub.error);
        return 1;
    }
    Panel panel(hub);
    if (!app.arguments().contains("--tray") || !panel.hasTray()) panel.restore();
    return app.exec();
}
