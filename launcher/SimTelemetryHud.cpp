#include "SimTelemetryHud.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

namespace {

QString formatSecondsClock(double totalSec) {
    if (totalSec < 0.0) totalSec = 0.0;
    const int whole = static_cast<int>(totalSec);
    const int hrs = whole / 3600;
    const int mins = (whole % 3600) / 60;
    const int secs = whole % 60;
    const int tenths = static_cast<int>((totalSec - static_cast<double>(whole)) * 10.0);
    if (hrs > 0) {
        return QString("%1:%2:%3")
            .arg(hrs, 2, 10, QChar('0'))
            .arg(mins, 2, 10, QChar('0'))
            .arg(secs, 2, 10, QChar('0'));
    }
    return QString("%1:%2.%3")
        .arg(mins, 2, 10, QChar('0'))
        .arg(secs, 2, 10, QChar('0'))
        .arg(tenths);
}

const char* laserModeText(uint32_t mode) noexcept {
    switch (mode) {
        case 0: return "CW Vector";
        case 1: return "Support CW";
        case 2: return "Pulsed Point";
        default: return "CW";
    }
}

} // namespace

SimTelemetryHud::SimTelemetryHud(QWidget* parent)
    : QFrame(parent) {
    setObjectName("SimTelemetryHud");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(316);
    setStyleSheet(
        "QFrame#SimTelemetryHud {"
        "   background-color: rgba(15, 23, 42, 224);"
        "   border: 1px solid #334155;"
        "   border-radius: 7px;"
        "}"
        "QFrame#SimTelemetryHud QLabel {"
        "   color: #E2E8F0;"
        "   background: transparent;"
        "   font-family: 'Segoe UI', Arial, sans-serif;"
        "   font-size: 8.5pt;"
        "}"
    );

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(5);

    // Header row
    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(6);
    auto* title = new QLabel("<b>LASER TELEMETRY</b>", this);
    title->setStyleSheet("color: #94A3B8; font-size: 8pt; letter-spacing: 0.8px;");
    hdrRow->addWidget(title);
    hdrRow->addStretch();

    m_stateBadge = new QLabel("IDLE", this);
    m_stateBadge->setStyleSheet(
        "background-color: #1E293B; color: #94A3B8; font-weight: 700; font-size: 7.5pt;"
        "padding: 2px 7px; border-radius: 3px; border: 1px solid #475569;");
    hdrRow->addWidget(m_stateBadge);
    root->addLayout(hdrRow);

    // Primary 3-column KPI strip: Power | Scan Speed | Jump Speed
    auto* kpiGrid = new QGridLayout();
    kpiGrid->setHorizontalSpacing(8);
    kpiGrid->setVerticalSpacing(1);

    auto makeKpiHeader = [this](const QString& text) {
        auto* lbl = new QLabel(text, this);
        lbl->setStyleSheet("color: #94A3B8; font-size: 7.5pt;");
        return lbl;
    };
    auto makeKpiVal = [this](const QString& colorHex) {
        auto* lbl = new QLabel("--", this);
        lbl->setStyleSheet(QString(
            "color: %1; font-family: 'Consolas', monospace; font-size: 10.5pt; font-weight: 700;")
            .arg(colorHex));
        return lbl;
    };

    kpiGrid->addWidget(makeKpiHeader("Laser Power"), 0, 0);
    kpiGrid->addWidget(makeKpiHeader("Scan Speed"), 0, 1);
    kpiGrid->addWidget(makeKpiHeader("Jump Speed"), 0, 2);

    m_powerValue = makeKpiVal("#F87171");
    m_scanSpeedValue = makeKpiVal("#38BDF8");
    m_jumpSpeedValue = makeKpiVal("#A3E635");
    kpiGrid->addWidget(m_powerValue, 1, 0);
    kpiGrid->addWidget(m_scanSpeedValue, 1, 1);
    kpiGrid->addWidget(m_jumpSpeedValue, 1, 2);
    root->addLayout(kpiGrid);

    auto* sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet("background-color: #334155; max-height: 1px; border: none;");
    root->addWidget(sep);

    // Detail rows
    auto* detailGrid = new QGridLayout();
    detailGrid->setHorizontalSpacing(6);
    detailGrid->setVerticalSpacing(3);
    detailGrid->setColumnStretch(1, 1);

    auto addRow = [&](int row, const QString& key, QWidget* valWidget) {
        auto* k = new QLabel(key, this);
        k->setStyleSheet("color: #94A3B8; font-size: 8pt;");
        detailGrid->addWidget(k, row, 0);
        detailGrid->addWidget(valWidget, row, 1);
    };

    auto makeMonoVal = [this]() {
        auto* l = new QLabel("--", this);
        l->setStyleSheet("color: #F1F5F9; font-family: 'Consolas', monospace; font-size: 8.5pt; font-weight: 600;");
        return l;
    };

    m_multiplierValue = makeMonoVal();
    m_layerValue = makeMonoVal();
    m_zHeightValue = makeMonoVal();
    m_partValue = new QLabel("--", this);
    m_partValue->setStyleSheet("color: #F8FAFC; font-weight: 600; font-size: 8.5pt;");

    auto* segRowWidget = new QWidget(this);
    segRowWidget->setStyleSheet("background: transparent;");
    auto* segRow = new QHBoxLayout(segRowWidget);
    segRow->setContentsMargins(0, 0, 0, 0);
    segRow->setSpacing(5);
    m_segmentSwatch = new QLabel(this);
    m_segmentSwatch->setFixedSize(10, 10);
    m_segmentSwatch->setStyleSheet("background-color: #38BDF8; border-radius: 2px; border: 1px solid #0F172A;");
    m_segmentValue = new QLabel("--", this);
    m_segmentValue->setStyleSheet("color: #F8FAFC; font-weight: 600; font-size: 8pt;");
    segRow->addWidget(m_segmentSwatch);
    segRow->addWidget(m_segmentValue, 1);

    m_opticsValue = makeMonoVal();
    m_clockValue = makeMonoVal();
    m_posValue = makeMonoVal();

    addRow(0, "Multiplier:", m_multiplierValue);
    addRow(1, "Layer:", m_layerValue);
    addRow(2, "Z / dZ:", m_zHeightValue);
    addRow(3, "Part:", m_partValue);
    addRow(4, "Segment:", segRowWidget);
    addRow(5, "Mode/VED:", m_opticsValue);
    addRow(6, "Sim Clock:", m_clockValue);
    addRow(7, "Beam XY:", m_posValue);

    root->addLayout(detailGrid);
    resetTelemetry();
}

void SimTelemetryHud::setJobInfo(const sim::SimJobInfo& info) {
    m_layerValue->setText(QString("1 / %1").arg(info.totalLayers));
    m_zHeightValue->setText(QString("0.000 mm  (dZ %1 mm)")
                                .arg(static_cast<double>(info.nominalLayerThicknessMm), 0, 'f', 3));
    m_stateBadge->setText("READY");
    m_stateBadge->setStyleSheet(
        "background-color: #064E3B; color: #6EE7B7; font-weight: 700; font-size: 7.5pt;"
        "padding: 2px 7px; border-radius: 3px; border: 1px solid #059669;");
}

void SimTelemetryHud::resetTelemetry() {
    m_stateBadge->setText("NO FILE");
    m_stateBadge->setStyleSheet(
        "background-color: #1E293B; color: #94A3B8; font-weight: 700; font-size: 7.5pt;"
        "padding: 2px 7px; border-radius: 3px; border: 1px solid #475569;");
    m_powerValue->setText("0.0 W");
    m_scanSpeedValue->setText("-- mm/s");
    m_jumpSpeedValue->setText("-- mm/s");
    m_multiplierValue->setText("10x");
    m_layerValue->setText("-- / --");
    m_zHeightValue->setText("-- mm");
    m_partValue->setText("--");
    m_segmentValue->setText("--");
    m_segmentSwatch->setStyleSheet("background-color: #475569; border-radius: 2px;");
    m_opticsValue->setText("--");
    m_clockValue->setText("00:00.0 / Wall 00:00.0");
    m_posValue->setText("X: 0.00  Y: 0.00 mm");
}

void SimTelemetryHud::updateTelemetry(const sim::SimTelemetrySnapshot& snap) {
    if (!snap.hasJob) {
        resetTelemetry();
        return;
    }

    if (snap.isLasing) {
        m_stateBadge->setText(snap.isPointExposure ? "LASER PULSE" : "LASER ON");
        m_stateBadge->setStyleSheet(
            "background-color: #7F1D1D; color: #FECACA; font-weight: 800; font-size: 7.5pt;"
            "padding: 2px 7px; border-radius: 3px; border: 1px solid #EF4444;");
    } else if (snap.isPlaying) {
        m_stateBadge->setText("JUMP MOVE");
        m_stateBadge->setStyleSheet(
            "background-color: #1E3A8A; color: #BAE6FD; font-weight: 700; font-size: 7.5pt;"
            "padding: 2px 7px; border-radius: 3px; border: 1px solid #38BDF8;");
    } else {
        m_stateBadge->setText("PAUSED");
        m_stateBadge->setStyleSheet(
            "background-color: #78350F; color: #FDE68A; font-weight: 700; font-size: 7.5pt;"
            "padding: 2px 7px; border-radius: 3px; border: 1px solid #F59E0B;");
    }

    m_powerValue->setText(QString("%1 W").arg(static_cast<double>(snap.laserPowerW), 0, 'f', 1));
    m_scanSpeedValue->setText(QString("%1 mm/s").arg(static_cast<double>(snap.scanSpeedMmS), 0, 'f', 0));
    m_jumpSpeedValue->setText(QString("%1 mm/s").arg(static_cast<double>(snap.jumpSpeedMmS), 0, 'f', 0));

    const QString multStr = (snap.speedMultiplier < 10.0)
        ? QString::number(snap.speedMultiplier, 'f', 1)
        : QString::number(snap.speedMultiplier, 'f', 0);
    m_multiplierValue->setText(QString("%1x  (eff %2 mm/s)")
                                   .arg(multStr)
                                   .arg(snap.effectiveScanSpeedMmS, 0, 'f', 0));

    m_layerValue->setText(QString("%1 / %2").arg(snap.layerIndex + 1).arg(snap.totalLayers));
    m_zHeightValue->setText(QString("%1 mm  (dZ %2 mm)")
                                .arg(static_cast<double>(snap.zHeightMm), 0, 'f', 3)
                                .arg(static_cast<double>(snap.layerThicknessMm), 0, 'f', 3));

    const QString pName = snap.partName.isEmpty() ? QString("Global") : snap.partName;
    m_partValue->setText(QString("#%1 %2").arg(snap.partId).arg(pName));

    const QString segName = snap.segmentLabel.isEmpty() ? QString("--") : snap.segmentLabel;
    m_segmentValue->setText(QString("%1 [%2]").arg(segName, snap.categoryName));
    const QString hex = snap.segmentColorHex.isEmpty() ? QString("#38BDF8") : snap.segmentColorHex;
    m_segmentSwatch->setStyleSheet(
        QString("background-color: %1; border-radius: 2px; border: 1px solid #F8FAFC;").arg(hex));

    m_opticsValue->setText(QString("%1 | F %2 mm | %3 J/mm3")
                               .arg(laserModeText(snap.laserMode))
                               .arg(static_cast<double>(snap.focusMm), 0, 'f', 2)
                               .arg(static_cast<double>(snap.vedJPerMm3), 0, 'f', 1));

    m_clockValue->setText(QString("%1 / Wall %2")
                              .arg(formatSecondsClock(snap.cumulativeSimTimeSec),
                                   formatSecondsClock(snap.elapsedWallTimeSec)));

    m_posValue->setText(QString("X: %1  Y: %2 mm")
                            .arg(static_cast<double>(snap.laserX), 0, 'f', 2)
                            .arg(static_cast<double>(snap.laserY), 0, 'f', 2));
}
