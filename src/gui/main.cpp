/**
 * @file main.cpp
 * @brief 管理控制台入口：启动 Qt 应用并显示主窗口。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"

#include <QApplication>

int main(int argc, char* argv[]) {
    // 应用身份：后续日志与配置默认路径（exe 同目录，跨平台纪律收敛到 appConfigDir）会用到
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("NexaLink"));
    app.setOrganizationName(QStringLiteral("NexaLink"));

    MainWindow window;
    window.show();

    return app.exec();
}
