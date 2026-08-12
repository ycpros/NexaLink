/**
 * @file main.cpp
 * @brief 管理控制台入口：应用主题 + 命令行解析 + 主窗口。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>

int main(int argc, char* argv[]) {
    // 应用身份：后续日志与配置默认路径（exe 同目录，跨平台纪律收敛到 appConfigDir）会用到
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("NexaLink"));
    app.setOrganizationName(QStringLiteral("NexaLink"));

    // 全局暗色主题（Fusion + 暗色 QPalette）：须在任何控件创建之前调用（Theme.cpp）——
    // spec：Fusion 暗色主题与图标资源在全部页面一致
    applyDarkTheme(app);

    // --config-dir <目录>：覆盖默认配置目录（exe 同目录），spec 用户故事 30——多部署共存。
    // WIN32 GUI 子系统无控制台，参数经 QCommandLineParser（Qt6::Core）解析，无 getopt 依赖；
    // 解析结果经 EngineBridge 转交引擎启动接线（Engine::start(configDir)，ticket 16 挂账）
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("NexaLink 管理控制台（通用通信服务器）"));
    const QCommandLineOption configDirOption(
        QStringLiteral("config-dir"),
        QStringLiteral("指定配置目录（server.json/clients.json/routes.json 所在；默认：可执行文件同目录）"),
        QStringLiteral("dir"));
    parser.addOption(configDirOption);
    parser.process(app);
    const QString configDir = parser.value(configDirOption);

    MainWindow window(configDir);
    window.show();

    // 退出码：正常关闭 0；初始化失败（启动失败分级 ③）经 qApp->exit(1) 退出——
    // 引擎启动错误结构化返回（spec：初始化失败退出码 1）
    return app.exec();
}
