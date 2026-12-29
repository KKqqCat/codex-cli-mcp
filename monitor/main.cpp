#include "panel.h"
#include "art.h"

int main(int argc, char **argv) {
    Art::configureTextRendering();
    QApplication app(argc, argv);
    app.setApplicationName("Codex CLI MCP Console");
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    app.setFont(Art::font(13));
    app.setWindowIcon(Art::logo());
    app.setStyleSheet(Art::styleSheet());
    auto dir = qEnvironmentVariable("CODEX_MONITOR_DIR");
    if (dir.isEmpty()) dir = qEnvironmentVariable("LOCALAPPDATA",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)) + "/CodexCliMcp";
    Hub hub(dir);
    QString page;
    for (const auto &name:QStringList{"settings","history","usage"})
        if (app.arguments().contains("--"+name)) {page=name; break;}
    const auto result = hub.start(page);
    if (result == Hub::Raised) return 0;
    if (result == Hub::Failed) {
        QMessageBox::critical(nullptr, "Codex CLI MCP Console", hub.error);
        return 1;
    }
    Panel panel(hub);
    panel.showPage(page);
    if (!app.arguments().contains("--tray") || !panel.hasTray()) panel.restore();
    return app.exec();
}
