#include "ThermalLegendWidget.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "io/thermalsegmentpalette.h"

ThermalLegendWidget::ThermalLegendWidget(QWidget* parent)
    : QFrame(parent) {
    setObjectName("ThermalLegendWidget");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(262);
    setMaximumHeight(360);
    setStyleSheet(
        "QFrame#ThermalLegendWidget {"
        "   background-color: rgba(15, 23, 42, 224);"
        "   border: 1px solid #334155;"
        "   border-radius: 7px;"
        "}"
        "QFrame#ThermalLegendWidget QLabel {"
        "   color: #E2E8F0;"
        "   background: transparent;"
        "   font-size: 8pt;"
        "}"
        "QFrame#ThermalLegendWidget QCheckBox {"
        "   color: #E2E8F0;"
        "   background: transparent;"
        "   font-size: 8pt;"
        "   spacing: 5px;"
        "}"
        "QFrame#ThermalLegendWidget QPushButton {"
        "   background-color: #1E293B;"
        "   color: #CBD5E1;"
        "   border: 1px solid #475569;"
        "   border-radius: 3px;"
        "   padding: 2px 8px;"
        "   font-size: 7.5pt;"
        "   font-weight: 600;"
        "}"
        "QFrame#ThermalLegendWidget QPushButton:hover {"
        "   background-color: #334155;"
        "}"
    );

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 7, 8, 7);
    root->setSpacing(5);

    auto* headerRow = new QHBoxLayout();
    auto* title = new QLabel("<b>THERMAL SEGMENTS (22)</b>", this);
    title->setStyleSheet("color: #94A3B8; font-size: 7.5pt; letter-spacing: 0.6px;");
    headerRow->addWidget(title);
    headerRow->addStretch();

    auto* btnAll = new QPushButton("All", this);
    auto* btnNone = new QPushButton("None", this);
    connect(btnAll, &QPushButton::clicked, this, &ThermalLegendWidget::onSelectAll);
    connect(btnNone, &QPushButton::clicked, this, &ThermalLegendWidget::onSelectNone);
    headerRow->addWidget(btnAll);
    headerRow->addWidget(btnNone);
    root->addLayout(headerRow);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet("QScrollArea { background: transparent; }");

    auto* listHost = new QWidget(scroll);
    listHost->setStyleSheet("background: transparent;");
    auto* listLayout = new QVBoxLayout(listHost);
    listLayout->setContentsMargins(0, 0, 4, 0);
    listLayout->setSpacing(3);

    for (uint32_t styleId = 1; styleId <= 22; ++styleId) {
        const uint32_t idx = styleId - 1;
        const auto dc = marc::thermalStyleIdDarkColor(styleId);
        const char* label = marc::thermalStyleIdDisplayLabel(styleId);

        auto* rowWidget = new QWidget(listHost);
        auto* row = new QHBoxLayout(rowWidget);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(5);

        auto* swatch = new QLabel(rowWidget);
        swatch->setFixedSize(10, 10);
        swatch->setStyleSheet(
            QString("background-color: %1; border-radius: 2px; border: 1px solid #0F172A;")
                .arg(dc.hex));

        auto* cb = new QCheckBox(QString::fromLatin1(label), rowWidget);
        cb->setChecked(true);
        connect(cb, &QCheckBox::toggled, this, &ThermalLegendWidget::onItemToggled);

        auto* cnt = new QLabel("0", rowWidget);
        cnt->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        cnt->setStyleSheet("color: #64748B; font-family: 'Consolas', monospace; font-size: 7.5pt;");

        row->addWidget(swatch);
        row->addWidget(cb, 1);
        row->addWidget(cnt);
        listLayout->addWidget(rowWidget);

        m_checks[idx] = cb;
        m_countLabels[idx] = cnt;
    }
    listLayout->addStretch();
    scroll->setWidget(listHost);
    root->addWidget(scroll, 1);
}

void ThermalLegendWidget::updateLayerSegmentCounts(const std::array<uint32_t, 22>& counts) {
    for (std::size_t i = 0; i < 22; ++i) {
        if (!m_countLabels[i]) continue;
        const uint32_t c = counts[i];
        m_countLabels[i]->setText(QString::number(c));
        m_countLabels[i]->setStyleSheet(
            c > 0
                ? "color: #93C5FD; font-family: 'Consolas', monospace; font-size: 7.5pt; font-weight: 700;"
                : "color: #475569; font-family: 'Consolas', monospace; font-size: 7.5pt;");
    }
}

void ThermalLegendWidget::onSelectAll() {
    for (QCheckBox* cb : m_checks) {
        if (!cb) continue;
        cb->blockSignals(true);
        cb->setChecked(true);
        cb->blockSignals(false);
    }
    m_mask = 0x003FFFFFu;
    emit visibilityMaskChanged(m_mask);
}

void ThermalLegendWidget::onSelectNone() {
    for (QCheckBox* cb : m_checks) {
        if (!cb) continue;
        cb->blockSignals(true);
        cb->setChecked(false);
        cb->blockSignals(false);
    }
    m_mask = 0u;
    emit visibilityMaskChanged(m_mask);
}

void ThermalLegendWidget::onItemToggled() {
    uint32_t mask = 0u;
    for (uint32_t i = 0; i < 22u; ++i) {
        if (m_checks[i] && m_checks[i]->isChecked()) {
            mask |= (1u << i);
        }
    }
    if (m_mask != mask) {
        m_mask = mask;
        emit visibilityMaskChanged(m_mask);
    }
}
