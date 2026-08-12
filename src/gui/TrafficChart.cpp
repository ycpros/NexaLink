/**
 * @file TrafficChart.cpp
 * @brief 实时流量图实现：环形缓冲写入 + QPainter 自绘（网格/刻度/折线/图例）。
 *
 * @project NexaLink Server
 */

#include "TrafficChart.h"

#include <QPainter>
#include <QPainterPath>
#include <QString>

#include <algorithm>  // std::max
#include <cmath>      // std::pow / std::floor / std::log10

#include "Format.h"

namespace {

// 流量图配色（暗色主题下与原型 chart 色一致：RX 青 / TX 蓝；图例与线条同色）
constexpr auto kRxColor = QColor(0x53, 0xd8, 0xd8);   // RX 线（青）
constexpr auto kTxColor = QColor(0x4d, 0xa3, 0xff);   // TX 线（蓝）
constexpr auto kGridColor = QColor(0x2d, 0x36, 0x42);  // 网格线（弱化暗灰）
constexpr auto kAxisColor = QColor(0x8a, 0x94, 0xa3);  // 刻度文本（弱化灰）

// 网格横线数（含 0 线；Y 轴标注间隔 = 上限/格数）
constexpr int kGridLines = 4;

// Y 轴上限取整到友好刻度（1/2/5 × 10^n；如 7321 → 10000、3400 → 5000、
// 123 → 200、45 → 50）。零/空窗口返回 0（绘制侧兜底为 1）
double niceCeil(double value) {
    if (value <= 0) {
        return 0;
    }
    // 数量级与首位数：log10 取阶，首位数除以阶后 ∈ [1,10)
    const double magnitude = std::pow(10.0, std::floor(std::log10(value)));
    const double leading = value / magnitude;
    // 首位数向 1/2/5/10 的相邻上界取整（4 档友好刻度）
    const double target = leading <= 1.0 ? 1.0 : (leading <= 2.0 ? 2.0 : (leading <= 5.0 ? 5.0 : 10.0));
    return target * magnitude;
}

}  // namespace

TrafficChart::TrafficChart(QWidget* parent) : QWidget(parent) {
    // 环形缓冲预分配（固定容量，写入零拷贝覆盖）
    m_rx.fill(0.0, kSamples);
    m_tx.fill(0.0, kSamples);

    // 合并刷新定时器：100ms 节拍调 update()（Qt 合并同帧多个重绘请求，防快照突发重绘过密；
    // 数据写入与重绘解耦——appendSample 只改缓冲，重绘由本定时器驱动，research 4.3 合并节流）
    m_refreshTimer.setInterval(100);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this]() { update(); });
    m_refreshTimer.start();

    // 最小高度：保证折线可见（上下留白 20px）
    setMinimumHeight(160);
}

void TrafficChart::appendSample(double rxBytesPerSec, double txBytesPerSec) {
    // 环形覆盖写入：写指针递增（越界回绕），样本数在容量内递增
    m_rx[m_head] = rxBytesPerSec;
    m_tx[m_head] = txBytesPerSec;
    m_head = (m_head + 1) % kSamples;
    if (m_count < kSamples) {
        ++m_count;
    }
}

void TrafficChart::reset() {
    m_rx.fill(0.0);
    m_tx.fill(0.0);
    m_head = 0;
    m_count = 0;
    update();
}

double TrafficChart::maxRate() const {
    double max = 0.0;
    for (int i = 0; i < m_count; ++i) {
        max = std::max(max, m_rx[i]);
        max = std::max(max, m_tx[i]);
    }
    return max;
}

void TrafficChart::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 步骤 1：绘图区几何（内边距：左 46px 放 Y 轴标注、底 20px 放 X 轴与图例）
    const int plotTop = 8;
    const int plotBottom = height() - 24;
    const int plotLeft = 46;
    const int plotRight = width() - 8;
    const int plotWidth = plotRight - plotLeft;
    const int plotHeight = plotBottom - plotTop;
    if (plotWidth <= 0 || plotHeight <= 0) {
        return;  // 窗口过小（最小高度已约束，防御初始布局瞬间）
    }

    // 步骤 2：Y 轴上限（友好刻度取整；无样本时兜底 1 使网格可绘制）
    const double maxY = std::max(1.0, niceCeil(maxRate()));

    // 步骤 3：网格与 Y 轴标注（kGridLines 条水平线，从 0 到上限等距；标注 = 上限 × 行序/格数）
    painter.setPen(QPen(kGridColor, 1));
    for (int i = 0; i <= kGridLines; ++i) {
        const double ratio = static_cast<double>(i) / kGridLines;
        const int y = plotBottom - static_cast<int>(ratio * plotHeight);
        painter.drawLine(plotLeft, y, plotRight, y);
        // Y 轴标注（左侧对齐绘图区左缘；格式化字节速率）
        const double value = maxY * ratio;
        painter.setPen(kAxisColor);
        painter.drawText(QRect(0, y - 8, plotLeft - 6, 16), Qt::AlignRight | Qt::AlignVCenter,
                         nexalink_gui::formatBytesPerSec(static_cast<uint64_t>(value)));
        painter.setPen(QPen(kGridColor, 1));
    }

    // 步骤 4：X 轴标签（「-60s」左端 /「now」右端，与样本时序对应：最右 = 最新样本）
    painter.setPen(kAxisColor);
    painter.drawText(QRect(plotLeft, plotBottom + 2, plotWidth, 18), Qt::AlignLeft,
                     QStringLiteral("-60s"));
    painter.drawText(QRect(plotLeft, plotBottom + 2, plotWidth, 18), Qt::AlignRight,
                     QStringLiteral("now"));

    // 步骤 5：折线——样本值映射到绘图区（值 → Y 线性映射，时间轴均匀分布在最近 m_count 点；
    // 样本从最旧到最新横坐标递增，最新样本贴绘图区右缘）
    if (m_count > 1) {
        // 折线构建辅助：样本序 i（旧→新）→ 像素坐标；值 0 绘制在 0 线上
        const auto toPoint = [&](int i, double value) {
            const double x = plotRight - (m_count - 1 - i) * (static_cast<double>(plotWidth) /
                                                              std::max(1, m_count - 1));
            const double y = plotBottom - value / maxY * plotHeight;
            return QPointF(x, y);
        };
        // 单条曲线绘制（color: 曲线颜色；series: 环形缓冲；两条曲线复用同一映射）
        const auto drawSeries = [&](const QColor& color, const QVector<double>& series) {
            QPainterPath path;
            for (int i = 0; i < m_count; ++i) {
                // 环形缓冲线性化：写指针前段 = 最旧样本（head 回绕后，旧样本在 head 之后）
                const int index = (m_head + i) % kSamples;
                const QPointF pt = toPoint(i, series[index]);
                if (i == 0) {
                    path.moveTo(pt);
                } else {
                    path.lineTo(pt);
                }
            }
            painter.setPen(QPen(color, 2));
            painter.drawPath(path);
        };
        drawSeries(kRxColor, m_rx);
        drawSeries(kTxColor, m_tx);
    }

    // 步骤 6：图例（右上角：色块 + 名称；当前速率标注跟随鼠标悬停留 MVP 后）
    const int legendX = plotRight - 76;
    painter.setPen(Qt::NoPen);
    painter.setBrush(kRxColor);
    painter.drawRect(legendX, plotTop + 2, 10, 10);
    painter.setBrush(kTxColor);
    painter.drawRect(legendX + 38, plotTop + 2, 10, 10);
    painter.setPen(kAxisColor);
    painter.drawText(QRect(legendX + 12, plotTop, 34, 14), Qt::AlignLeft, QStringLiteral("RX"));
    painter.drawText(QRect(legendX + 50, plotTop, 34, 14), Qt::AlignLeft, QStringLiteral("TX"));
}
