#pragma once
// ============================================================================
// ThermalLegendWidget.h - Interactive 22-segment DMLS thermal color legend
// ============================================================================

#include <QFrame>

#include <array>
#include <cstdint>

class QCheckBox;
class QLabel;

class ThermalLegendWidget : public QFrame {
    Q_OBJECT

public:
    explicit ThermalLegendWidget(QWidget* parent = nullptr);
    ~ThermalLegendWidget() override = default;

    uint32_t visibilityMask() const noexcept { return m_mask; }
    void updateLayerSegmentCounts(const std::array<uint32_t, 22>& counts);

signals:
    void visibilityMaskChanged(uint32_t newMask);

private slots:
    void onSelectAll();
    void onSelectNone();
    void onItemToggled();

private:
    std::array<QCheckBox*, 22> m_checks{};
    std::array<QLabel*, 22> m_countLabels{};
    uint32_t m_mask = 0x003FFFFFu; // All 22 thermal segments visible by default
};
