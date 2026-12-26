#include "RibbonBar.h"

#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSize>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "RibbonIcons.h"

// ============================================================================
// RibbonGroup
// ============================================================================
RibbonGroup::RibbonGroup(const QString& title, QWidget* parent)
    : QFrame(parent) {
    setObjectName("RibbonGroup");
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(4, 2, 4, 2);
    outer->setSpacing(6);

    auto* col = new QVBoxLayout();
    col->setContentsMargins(2, 1, 2, 0);
    col->setSpacing(2);

    m_contentLayout = new QHBoxLayout();
    m_contentLayout->setContentsMargins(0, 0, 0, 0);
    m_contentLayout->setSpacing(4);
    col->addLayout(m_contentLayout, 1);

    m_titleLabel = new QLabel(title.toUpper(), this);
    m_titleLabel->setAlignment(Qt::AlignCenter);
    m_titleLabel->setStyleSheet(
        "QLabel { color: #64748B; font-size: 7pt; font-weight: 700; letter-spacing: 0.6px; }");
    col->addWidget(m_titleLabel, 0);

    outer->addLayout(col);

    auto* sep = new QFrame(this);
    sep->setFrameShape(QFrame::VLine);
    sep->setStyleSheet("QFrame { background-color: #CBD5E1; max-width: 1px; border: none; margin: 4px 0px; }");
    outer->addWidget(sep);
}

void RibbonGroup::addWidget(QWidget* w) {
    if (w && m_contentLayout) {
        m_contentLayout->addWidget(w);
    }
}

// ============================================================================
// RibbonBar
// ============================================================================
RibbonBar::RibbonBar(QWidget* parent)
    : QFrame(parent) {
    setObjectName("RibbonBar");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setStyleSheet(
        "QFrame#RibbonBar {"
        "   background-color: #EAEEF4;"
        "   border-bottom: 1px solid #B8C2CE;"
        "}"
        "QTabWidget#RibbonTabs::pane {"
        "   background-color: #F4F6FA;"
        "   border-top: 1px solid #CBD5E1;"
        "   border-bottom: none;"
        "}"
        "QTabWidget#RibbonTabs QTabBar::tab {"
        "   background-color: transparent;"
        "   color: #334155;"
        "   font-weight: 700;"
        "   font-size: 9pt;"
        "   padding: 5px 16px;"
        "   margin-right: 2px;"
        "   border-top-left-radius: 5px;"
        "   border-top-right-radius: 5px;"
        "   border: 1px solid transparent;"
        "   border-bottom: none;"
        "}"
        "QTabWidget#RibbonTabs QTabBar::tab:hover {"
        "   background-color: #DCE3ED;"
        "   color: #0F172A;"
        "}"
        "QTabWidget#RibbonTabs QTabBar::tab:selected {"
        "   background-color: #F4F6FA;"
        "   color: #1D4ED8;"
        "   border-color: #CBD5E1;"
        "}"
        "QToolButton#RibbonLargeBtn {"
        "   background-color: transparent;"
        "   color: #0F172A;"
        "   border: 1px solid transparent;"
        "   border-radius: 5px;"
        "   padding: 4px 6px;"
        "   font-size: 8pt;"
        "   font-weight: 600;"
        "}"
        "QToolButton#RibbonLargeBtn:hover {"
        "   background-color: #E2E8F0;"
        "   border-color: #94A3B8;"
        "}"
        "QToolButton#RibbonLargeBtn:pressed {"
        "   background-color: #CBD5E1;"
        "}"
        "QToolButton#RibbonLargeBtn:checked {"
        "   background-color: #DBEAFE;"
        "   color: #1E3A8A;"
        "   border-color: #3B82F6;"
        "}"
        "QToolButton#RibbonLargeBtn:disabled {"
        "   color: #94A3B8;"
        "}"
        "QToolButton#RibbonCompactBtn {"
        "   background-color: transparent;"
        "   color: #1E293B;"
        "   border: 1px solid transparent;"
        "   border-radius: 4px;"
        "   padding: 2px 7px;"
        "   font-size: 8pt;"
        "   font-weight: 600;"
        "}"
        "QToolButton#RibbonCompactBtn:hover {"
        "   background-color: #E2E8F0;"
        "   border-color: #94A3B8;"
        "}"
        "QToolButton#RibbonCompactBtn:checked {"
        "   background-color: #DBEAFE;"
        "   color: #1E3A8A;"
        "   border-color: #3B82F6;"
        "}"
        "QToolButton#RibbonCompactBtn:disabled {"
        "   color: #94A3B8;"
        "}"
    );

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---------- 1. Top Quick Access Bar + Mode Badge + Pinned EMERGENCY STOP ----------
    auto* quickStrip = new QFrame(this);
    quickStrip->setStyleSheet("QFrame { background-color: #DCE2EB; border-bottom: 1px solid #C4CDD8; }");
    auto* quickRow = new QHBoxLayout(quickStrip);
    quickRow->setContentsMargins(8, 3, 8, 3);
    quickRow->setSpacing(6);

    auto* brandLabel = new QLabel("<b>MarcSLM</b>", quickStrip);
    brandLabel->setStyleSheet(
        "QLabel { color: #0F172A; font-size: 9.5pt; padding-right: 6px; background: transparent; }");
    quickRow->addWidget(brandLabel);

    m_quickLeftLayout = new QHBoxLayout();
    m_quickLeftLayout->setContentsMargins(0, 0, 0, 0);
    m_quickLeftLayout->setSpacing(3);
    quickRow->addLayout(m_quickLeftLayout);

    quickRow->addStretch();

    m_modeBadge = new QLabel("LIVE HARDWARE MODE", quickStrip);
    m_modeBadge->setAlignment(Qt::AlignCenter);
    quickRow->addWidget(m_modeBadge);

    quickRow->addStretch();

    m_collapseBtn = new QToolButton(quickStrip);
    m_collapseBtn->setText("Collapse ^");
    m_collapseBtn->setToolTip("Collapse or expand the Ribbon bar (Ctrl+F1)");
    m_collapseBtn->setCursor(Qt::PointingHandCursor);
    m_collapseBtn->setStyleSheet(
        "QToolButton { background-color: #E2E8F0; color: #334155; border: 1px solid #94A3B8; "
        "border-radius: 4px; padding: 3px 8px; font-size: 8pt; font-weight: 600; }"
        "QToolButton:hover { background-color: #CBD5E1; }");
    connect(m_collapseBtn, &QToolButton::clicked, this, [this]() {
        setCollapsed(!m_collapsed);
    });
    quickRow->addWidget(m_collapseBtn);

    // Always-visible safety-critical EMERGENCY STOP button (never hidden behind any tab!)
    m_emergencyStopBtn = new QPushButton("EMERGENCY STOP", quickStrip);
    m_emergencyStopBtn->setIcon(RibbonIcons::icon(RibbonIconId::EmergencyStop, 18));
    m_emergencyStopBtn->setIconSize(QSize(18, 18));
    m_emergencyStopBtn->setMinimumHeight(28);
    m_emergencyStopBtn->setCursor(Qt::PointingHandCursor);
    m_emergencyStopBtn->setToolTip("Immediate Emergency Stop of all operations (Ctrl+Shift+E)");
    m_emergencyStopBtn->setStyleSheet(
        "QPushButton {"
        "   background-color: #DC2626;"
        "   color: #FFFFFF;"
        "   font-weight: 800;"
        "   font-size: 9pt;"
        "   letter-spacing: 0.6px;"
        "   border: 2px solid #991B1B;"
        "   border-radius: 5px;"
        "   padding: 3px 14px;"
        "}"
        "QPushButton:hover { background-color: #EF4444; border-color: #FCA5A5; }"
        "QPushButton:pressed { background-color: #991B1B; }"
    );
    quickRow->addWidget(m_emergencyStopBtn);

    root->addWidget(quickStrip);

    // ---------- 2. Ribbon Tab Bar & Group Pages ----------
    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setObjectName("RibbonTabs");
    m_tabWidget->setFixedHeight(112);
    connect(m_tabWidget->tabBar(), &QTabBar::tabBarClicked, this, &RibbonBar::onTabBarClicked);
    root->addWidget(m_tabWidget);

    setSimulationModeActive(false);
}

int RibbonBar::addRibbonTab(const QString& tabTitle) {
    auto* page = new QWidget(m_tabWidget);
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(6, 2, 6, 2);
    row->setSpacing(2);
    row->addStretch(1); // trailing stretch keeps groups left-packed
    return m_tabWidget->addTab(page, tabTitle);
}

RibbonGroup* RibbonBar::addGroup(int tabIndex, const QString& groupTitle) {
    QWidget* page = m_tabWidget->widget(tabIndex);
    if (!page) return nullptr;
    auto* row = qobject_cast<QHBoxLayout*>(page->layout());
    if (!row) return nullptr;

    auto* grp = new RibbonGroup(groupTitle, page);
    // Insert before the trailing stretch
    const int insertPos = (row->count() > 0) ? (row->count() - 1) : 0;
    row->insertWidget(insertPos, grp);
    return grp;
}

void RibbonBar::setCurrentTab(int tabIndex) {
    if (tabIndex >= 0 && tabIndex < m_tabWidget->count()) {
        m_tabWidget->setCurrentIndex(tabIndex);
    }
}

int RibbonBar::currentTab() const {
    return m_tabWidget ? m_tabWidget->currentIndex() : -1;
}

QToolButton* RibbonBar::addQuickAccessAction(QAction* action) {
    auto* btn = new QToolButton(this);
    btn->setDefaultAction(action);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(16, 16));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setStyleSheet(
        "QToolButton { background-color: transparent; color: #1E293B; border: 1px solid transparent; "
        "border-radius: 4px; padding: 2px 7px; font-size: 8pt; font-weight: 600; }"
        "QToolButton:hover { background-color: #CBD5E1; border-color: #94A3B8; }"
        "QToolButton:checked { background-color: #1D4ED8; color: #FFFFFF; border-color: #1E40AF; }");
    m_quickLeftLayout->addWidget(btn);
    return btn;
}

QToolButton* RibbonBar::addQuickAccessButton(const QString& text, const QIcon& icon, const QString& toolTip) {
    auto* btn = new QToolButton(this);
    btn->setText(text);
    btn->setIcon(icon);
    btn->setToolTip(toolTip);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(16, 16));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setStyleSheet(
        "QToolButton { background-color: transparent; color: #1E293B; border: 1px solid transparent; "
        "border-radius: 4px; padding: 2px 7px; font-size: 8pt; font-weight: 600; }"
        "QToolButton:hover { background-color: #CBD5E1; border-color: #94A3B8; }"
        "QToolButton:checked { background-color: #1D4ED8; color: #FFFFFF; border-color: #1E40AF; }");
    m_quickLeftLayout->addWidget(btn);
    return btn;
}

void RibbonBar::addQuickAccessSeparator() {
    auto* sep = new QFrame(this);
    sep->setFrameShape(QFrame::VLine);
    sep->setStyleSheet("QFrame { background-color: #94A3B8; max-width: 1px; border: none; margin: 3px 2px; }");
    m_quickLeftLayout->addWidget(sep);
}

void RibbonBar::setSimulationModeActive(bool simEnabled) {
    if (!m_modeBadge) return;
    if (simEnabled) {
        m_modeBadge->setText("SIMULATION MODE  --  SCANNER & OPC UA BYPASSED");
        m_modeBadge->setStyleSheet(
            "QLabel { background-color: #B45309; color: #FFFFFF; font-weight: 800; font-size: 8pt; "
            "letter-spacing: 0.5px; padding: 3px 12px; border-radius: 4px; }");
    } else {
        m_modeBadge->setText("LIVE MACHINE CONTROL MODE");
        m_modeBadge->setStyleSheet(
            "QLabel { background-color: #1E293B; color: #E2E8F0; font-weight: 700; font-size: 8pt; "
            "letter-spacing: 0.5px; padding: 3px 12px; border-radius: 4px; }");
    }
}

void RibbonBar::setCollapsed(bool collapsed) {
    if (m_collapsed == collapsed) return;
    m_collapsed = collapsed;
    if (m_collapsed) {
        const int barH = m_tabWidget->tabBar()->sizeHint().height();
        m_tabWidget->setFixedHeight(barH > 24 ? barH + 2 : 30);
        m_collapseBtn->setText("Expand v");
    } else {
        m_tabWidget->setFixedHeight(112);
        m_collapseBtn->setText("Collapse ^");
    }
    emit collapsedChanged(m_collapsed);
}

void RibbonBar::onTabBarClicked(int /*index*/) {
    if (m_collapsed) {
        setCollapsed(false);
    }
}

QToolButton* RibbonBar::makeLargeActionButton(QAction* action, const QIcon& icon, QWidget* parent) {
    auto* btn = new QToolButton(parent);
    btn->setObjectName("RibbonLargeBtn");
    if (!icon.isNull() && action) {
        action->setIcon(icon);
    }
    btn->setDefaultAction(action);
    btn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    btn->setIconSize(QSize(24, 24));
    btn->setMinimumSize(62, 62);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

QToolButton* RibbonBar::makeCompactActionButton(QAction* action, const QIcon& icon, QWidget* parent) {
    auto* btn = new QToolButton(parent);
    btn->setObjectName("RibbonCompactBtn");
    if (!icon.isNull() && action) {
        action->setIcon(icon);
    }
    btn->setDefaultAction(action);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(16, 16));
    btn->setMinimumHeight(24);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

QToolButton* RibbonBar::makeLargeButton(const QString& text, const QIcon& icon, const QString& toolTip, QWidget* parent) {
    auto* btn = new QToolButton(parent);
    btn->setObjectName("RibbonLargeBtn");
    btn->setText(text);
    btn->setIcon(icon);
    if (!toolTip.isEmpty()) btn->setToolTip(toolTip);
    btn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    btn->setIconSize(QSize(24, 24));
    btn->setMinimumSize(62, 62);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

QToolButton* RibbonBar::makeCompactButton(const QString& text, const QIcon& icon, const QString& toolTip, QWidget* parent) {
    auto* btn = new QToolButton(parent);
    btn->setObjectName("RibbonCompactBtn");
    btn->setText(text);
    btn->setIcon(icon);
    if (!toolTip.isEmpty()) btn->setToolTip(toolTip);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(16, 16));
    btn->setMinimumHeight(24);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}
