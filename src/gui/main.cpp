/**
 * @file main.cpp
 * @brief 管理控制台入口：应用主题 + 日志初始化 + 命令行解析 + 主窗口。
 *
 * @project NexaLink Server
 */

#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QMessageLogContext>
#include <QString>

#include "Util/logger.h"  // ZLToolKit 日志（AsyncLogWriter 挂载 + Qt 消息转发到统一日志流）

// Qt 应用日志 → ZLToolKit 日志流（「引擎与应用统一日志流」的应用侧：qDebug/qWarning 等
// 与引擎日志同界面展示，ticket 18 系统日志页）。
// 级别映射：QtDebug→Debug / QtInfo→Info / QtWarning→Warn / QtCritical|Fatal→Error。
// 约束：handler 内不得调用任何 Qt 日志宏（重入死循环）——仅转发 ZLToolKit 日志宏
//（任意线程可用，有 AsyncLogWriter 时入队列异步写出）
static void qtMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& message) {
    const std::string text = message.toStdString();
    switch (type) {
    case QtDebugMsg:
        DebugL << text;
        break;
    case QtInfoMsg:
        InfoL << text;
        break;
    case QtWarningMsg:
        WarnL << text;
        break;
    case QtCriticalMsg:
    case QtFatalMsg:
        ErrorL << text;
        break;
    }
}

int main(int argc, char* argv[]) {
    // 应用身份：后续日志与配置默认路径（exe 同目录，跨平台纪律收敛到 appConfigDir）会用到
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("NexaLink"));
    app.setOrganizationName(QStringLiteral("NexaLink"));

    // 全局暗色主题（Fusion + 暗色 QPalette）：须在任何控件创建之前调用（Theme.cpp）——
    // spec：Fusion 暗色主题与图标资源在全部页面一致
    applyDarkTheme(app);

    // ZLToolKit 日志初始化（进程级，任何引擎/窗口创建之前）：
    // ①异步 writer——引擎多 poller 线程并发打日志，无 writer 时 Logger 同步写通道且无锁
    //   （跨线程竞争共享状态崩溃，集成测试先例注释）；②Qt 消息转发（统一日志流）。
    // GUI 日志通道（引擎日志入界面）由 Engine 构造挂载，不在此处（引擎内部接线，ticket 18）
    toolkit::Logger::Instance().setWriter(std::make_shared<toolkit::AsyncLogWriter>());
    qInstallMessageHandler(qtMessageHandler);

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
    const int code = app.exec();
    // 显式释放日志 writer（日志线程退出）：ZLToolKit Logger 全局单例的静态析构顺序与
    // Qt 清理顺序不可控，先于 main 返回完成清理，避免退出阶段竞态（TestMain 同先例）
    toolkit::Logger::Instance().setWriter(nullptr);
    return code;
}
