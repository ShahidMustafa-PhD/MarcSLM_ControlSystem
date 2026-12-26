#pragma once
// ============================================================================
// SimTelemetryHud.h - Live DMLS laser & scan telemetry HUD overlay card
// ============================================================================

#include <QFrame>

#include "controllers/simplaybackcontroller.h"

class QLabel;

class SimTelemetryHud : public QFrame {
    Q_OBJECT

public:
    explicit SimTelemetryHud(QWidget* parent = nullptr);
    ~SimTelemetryHud() override = default;

    void setJobInfo(const sim::SimJobInfo& info);
    void updateTelemetry(const sim::SimTelemetrySnapshot& snap);
    void resetTelemetry();

private:
    QLabel* m_stateBadge = nullptr;
    QLabel* m_powerValue = nullptr;
    QLabel* m_scanSpeedValue = nullptr;
    QLabel* m_jumpSpeedValue = nullptr;
    QLabel* m_multiplierValue = nullptr;
    QLabel* m_layerValue = nullptr;
    QLabel* m_zHeightValue = nullptr;
    QLabel* m_partValue = nullptr;
    QLabel* m_segmentSwatch = nullptr;
    QLabel* m_segmentValue = nullptr;
    QLabel* m_opticsValue = nullptr;
    QLabel* m_clockValue = nullptr;
    QLabel* m_posValue = nullptr;
};
