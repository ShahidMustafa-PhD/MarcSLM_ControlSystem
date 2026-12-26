#pragma once
// ============================================================================
// RibbonBar.h - Industrial Top Ribbon Bar (Quick Access + Command Groups)
// ============================================================================
// Native Qt5 CAD/AM HMI Ribbon with:
//   - Always-visible Quick Access Bar + Mode Status Pill + pinned EMERGENCY STOP
//   - Tabbed Command Groups (File, Machine, Process, Simulation, View, Help)
//   - Collapsible tab body to maximize 3D viewport & Progress Log area
// ============================================================================

#include <QFrame>
#include <QIcon>
#include <QString>

class QAction;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

class RibbonGroup : public QFrame {
    Q_OBJECT

public:
    explicit RibbonGroup(const QString& title, QWidget* parent = nullptr);
    ~RibbonGroup() override = default;

    QHBoxLayout* contentLayout() const noexcept { return m_contentLayout; }
    void addWidget(QWidget* w);

private:
    QHBoxLayout* m_contentLayout = nullptr;
    QLabel* m_titleLabel = nullptr;
};

class RibbonBar : public QFrame {
    Q_OBJECT

public:
    explicit RibbonBar(QWidget* parent = nullptr);
    ~RibbonBar() override = default;

    // Tab management
    int addRibbonTab(const QString& tabTitle);
    RibbonGroup* addGroup(int tabIndex, const QString& groupTitle);
    void setCurrentTab(int tabIndex);
    int currentTab() const;

    // Quick Access Strip
    QToolButton* addQuickAccessAction(QAction* action);
    QToolButton* addQuickAccessButton(const QString& text, const QIcon& icon, const QString& toolTip);
    void addQuickAccessSeparator();
    QPushButton* emergencyStopButton() const noexcept { return m_emergencyStopBtn; }

    // Mode badge in Quick Access Strip
    void setSimulationModeActive(bool simEnabled);

    // Collapse / Expand ergonomics
    void setCollapsed(bool collapsed);
    bool isCollapsed() const noexcept { return m_collapsed; }

    // Standardized Ribbon button builders
    static QToolButton* makeLargeActionButton(QAction* action, const QIcon& icon, QWidget* parent = nullptr);
    static QToolButton* makeCompactActionButton(QAction* action, const QIcon& icon, QWidget* parent = nullptr);
    static QToolButton* makeLargeButton(const QString& text, const QIcon& icon, const QString& toolTip = QString(), QWidget* parent = nullptr);
    static QToolButton* makeCompactButton(const QString& text, const QIcon& icon, const QString& toolTip = QString(), QWidget* parent = nullptr);

signals:
    void collapsedChanged(bool collapsed);

private slots:
    void onTabBarClicked(int index);

private:
    QHBoxLayout* m_quickLeftLayout = nullptr;
    QLabel* m_modeBadge = nullptr;
    QToolButton* m_collapseBtn = nullptr;
    QPushButton* m_emergencyStopBtn = nullptr;
    QTabWidget* m_tabWidget = nullptr;
    bool m_collapsed = false;
};
