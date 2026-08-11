/**
 * @file main.cpp
 * @brief tx_cli 模拟客户端入口：骨架阶段仅输出用法说明。
 *
 * @project NexaLink Server
 */

#include <cstdio>

// 骨架占位：打印用法后退出。命令实现（连接/注册/心跳/发任意帧/模拟断开/解析失败帧）由后续切片填充。
// 跨平台纪律：后续实现不得依赖 Windows 控制台编码与平台 API（业务零 #ifdef _WIN32）。
int main() {
    std::printf(
        "tx_cli - NexaLink 模拟客户端（骨架版，命令由后续切片实现）\n"
        "\n"
        "规划中的命令：\n"
        "  --tcp/--udp <host:port>        连接服务器（TCP/UDP）\n"
        "  --register <id> <group> <type> 注册（type: 0=仿真节点 1=显示终端 2=传感器 3=通用）\n"
        "  --heartbeat                    周期发送心跳\n"
        "  --send <msgid> <hex>           发送业务消息（十六进制载荷）\n"
        "  --send-raw <hex>               发送任意帧（含帧头与 CRC）\n"
        "  --disconnect                   模拟断开\n"
        "\n");
    return 0;
}
