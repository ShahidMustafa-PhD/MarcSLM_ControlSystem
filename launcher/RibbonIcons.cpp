#include "RibbonIcons.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>

namespace RibbonIcons {

namespace {

QPixmap drawPixmap(RibbonIconId id, int sz) {
    QPixmap pm(sz, sz);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal s = static_cast<qreal>(sz) / 24.0;
    p.scale(s, s);

    auto penOf = [](const char* hex, qreal w = 1.9) {
        QPen pen(QColor(hex), w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        return pen;
    };

    switch (id) {
        case RibbonIconId::NewProject: {
            p.setPen(penOf("#1D4ED8"));
            p.setBrush(QColor("#EFF6FF"));
            QPolygonF doc;
            doc << QPointF(5, 3) << QPointF(14, 3) << QPointF(19, 8) << QPointF(19, 21) << QPointF(5, 21);
            p.drawPolygon(doc);
            p.setPen(penOf("#16A34A", 2.1));
            p.drawLine(QPointF(12, 11), QPointF(12, 17));
            p.drawLine(QPointF(9, 14), QPointF(15, 14));
            break;
        }
        case RibbonIconId::OpenProject:
        case RibbonIconId::SimLoadMarc: {
            const char* stroke = (id == RibbonIconId::SimLoadMarc) ? "#0284C7" : "#D97706";
            const char* fill = (id == RibbonIconId::SimLoadMarc) ? "#E0F2FE" : "#FEF3C7";
            p.setPen(penOf(stroke));
            p.setBrush(QColor(fill));
            QPolygonF folder;
            folder << QPointF(3, 6) << QPointF(9, 6) << QPointF(11, 8)
                   << QPointF(21, 8) << QPointF(21, 19) << QPointF(3, 19);
            p.drawPolygon(folder);
            if (id == RibbonIconId::SimLoadMarc) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor("#EF4444"));
                p.drawEllipse(QPointF(15.5, 13.5), 2.6, 2.6);
            }
            break;
        }
        case RibbonIconId::SaveProject:
        case RibbonIconId::SaveAs: {
            p.setPen(penOf("#1E40AF"));
            p.setBrush(QColor("#DBEAFE"));
            p.drawRoundedRect(QRectF(4, 4, 16, 16), 2, 2);
            p.setBrush(QColor("#FFFFFF"));
            p.drawRect(QRectF(7, 4, 9, 5));
            p.drawRect(QRectF(7, 13, 10, 7));
            break;
        }
        case RibbonIconId::AttachMarc:
        case RibbonIconId::AttachJson: {
            const char* col = (id == RibbonIconId::AttachMarc) ? "#0EA5E9" : "#8B5CF6";
            p.setPen(penOf(col, 2.0));
            QPainterPath clip;
            clip.moveTo(15, 7);
            clip.lineTo(9, 13);
            clip.arcTo(QRectF(6, 12, 6, 6), 135, 180);
            clip.lineTo(17, 10);
            clip.arcTo(QRectF(11, 4, 8, 8), -45, 180);
            clip.lineTo(7, 12);
            p.drawPath(clip);
            break;
        }
        case RibbonIconId::ExportFile: {
            p.setPen(penOf("#334155"));
            p.drawRoundedRect(QRectF(4, 12, 16, 8), 2, 2);
            p.setPen(penOf("#2563EB", 2.2));
            p.drawLine(QPointF(12, 15), QPointF(12, 4));
            p.drawLine(QPointF(12, 4), QPointF(8, 8));
            p.drawLine(QPointF(12, 4), QPointF(16, 8));
            break;
        }
        case RibbonIconId::GenerateSvg: {
            p.setPen(penOf("#7C3AED"));
            p.setBrush(QColor("#F3E8FF"));
            p.drawRoundedRect(QRectF(3, 4, 18, 16), 2.5, 2.5);
            p.setPen(penOf("#9333EA", 1.7));
            p.drawLine(QPointF(6, 16), QPointF(11, 8));
            p.drawLine(QPointF(11, 8), QPointF(15, 13));
            p.drawLine(QPointF(15, 13), QPointF(18, 9));
            break;
        }
        case RibbonIconId::Preferences:
        case RibbonIconId::ResetParams: {
            p.setPen(penOf("#475569", 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QPointF(12, 12), 6.5, 6.5);
            p.drawEllipse(QPointF(12, 12), 2.3, 2.3);
            p.drawLine(QPointF(12, 3), QPointF(12, 5.5));
            p.drawLine(QPointF(12, 18.5), QPointF(12, 21));
            p.drawLine(QPointF(3, 12), QPointF(5.5, 12));
            p.drawLine(QPointF(18.5, 12), QPointF(21, 12));
            break;
        }
        case RibbonIconId::ExitApp: {
            p.setPen(penOf("#DC2626", 2.0));
            p.drawLine(QPointF(10, 4), QPointF(5, 4));
            p.drawLine(QPointF(5, 4), QPointF(5, 20));
            p.drawLine(QPointF(5, 20), QPointF(10, 20));
            p.drawLine(QPointF(10, 12), QPointF(20, 12));
            p.drawLine(QPointF(16, 8), QPointF(20, 12));
            p.drawLine(QPointF(16, 16), QPointF(20, 12));
            break;
        }
        case RibbonIconId::OpcConnect: {
            p.setPen(penOf("#15803D", 2.0));
            p.setBrush(QColor("#DCFCE7"));
            p.drawEllipse(QPointF(7, 12), 3.5, 3.5);
            p.drawEllipse(QPointF(17, 7), 3.0, 3.0);
            p.drawEllipse(QPointF(17, 17), 3.0, 3.0);
            p.drawLine(QPointF(10, 10.5), QPointF(14.2, 8.2));
            p.drawLine(QPointF(10, 13.5), QPointF(14.2, 15.8));
            break;
        }
        case RibbonIconId::ScannerInit: {
            p.setPen(penOf("#7E22CE", 2.0));
            p.setBrush(QColor("#F3E8FF"));
            p.drawRoundedRect(QRectF(5, 3, 14, 7), 2, 2);
            p.setPen(penOf("#EF4444", 2.0));
            p.drawLine(QPointF(12, 10), QPointF(7, 20));
            p.drawLine(QPointF(12, 10), QPointF(17, 20));
            p.drawLine(QPointF(5, 20), QPointF(19, 20));
            break;
        }
        case RibbonIconId::SystemInit:
        case RibbonIconId::MachineStartUp: {
            const char* col = (id == RibbonIconId::MachineStartUp) ? "#1D4ED8" : "#0F766E";
            p.setPen(penOf(col, 2.2));
            p.drawArc(QRectF(5, 6, 14, 14), 125 * 16, 290 * 16);
            p.drawLine(QPointF(12, 3), QPointF(12, 12));
            break;
        }
        case RibbonIconId::ScannerPilotTest: {
            p.setPen(penOf("#D97706", 2.0));
            p.setBrush(QColor("#FEF3C7"));
            p.drawRect(QRectF(5, 5, 14, 14));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#EF4444"));
            p.drawEllipse(QPointF(19, 5), 2.5, 2.5);
            break;
        }
        case RibbonIconId::PowderFill: {
            p.setPen(penOf("#1D4ED8", 1.9));
            p.setBrush(QColor("#DBEAFE"));
            p.drawRect(QRectF(4, 13, 7, 7));
            p.drawRect(QRectF(13, 9, 7, 11));
            p.setPen(penOf("#0284C7", 2.0));
            p.drawLine(QPointF(4, 7), QPointF(20, 7));
            break;
        }
        case RibbonIconId::ProcessStart:
        case RibbonIconId::ProcessResume:
        case RibbonIconId::SimPlay: {
            const char* fill = (id == RibbonIconId::SimPlay) ? "#0EA5E9" : "#16A34A";
            const char* stroke = (id == RibbonIconId::SimPlay) ? "#0369A1" : "#166534";
            p.setPen(penOf(stroke, 1.6));
            p.setBrush(QColor(fill));
            QPolygonF tri;
            tri << QPointF(7, 5) << QPointF(19, 12) << QPointF(7, 19);
            p.drawPolygon(tri);
            break;
        }
        case RibbonIconId::ProcessPause:
        case RibbonIconId::SimPause: {
            p.setPen(penOf("#B45309", 1.5));
            p.setBrush(QColor("#F59E0B"));
            p.drawRoundedRect(QRectF(6, 5, 4.2, 14), 1, 1);
            p.drawRoundedRect(QRectF(13.8, 5, 4.2, 14), 1, 1);
            break;
        }
        case RibbonIconId::ProcessStop:
        case RibbonIconId::SimStopReset: {
            p.setPen(penOf("#991B1B", 1.5));
            p.setBrush(QColor("#DC2626"));
            p.drawRoundedRect(QRectF(6, 6, 12, 12), 1.5, 1.5);
            break;
        }
        case RibbonIconId::EmergencyStop: {
            p.setPen(penOf("#7F1D1D", 1.8));
            p.setBrush(QColor("#DC2626"));
            QPolygonF oct;
            oct << QPointF(8, 2) << QPointF(16, 2) << QPointF(22, 8) << QPointF(22, 16)
                << QPointF(16, 22) << QPointF(8, 22) << QPointF(2, 16) << QPointF(2, 8);
            p.drawPolygon(oct);
            p.setPen(penOf("#FFFFFF", 2.4));
            p.drawLine(QPointF(8, 8), QPointF(16, 16));
            p.drawLine(QPointF(16, 8), QPointF(8, 16));
            break;
        }
        case RibbonIconId::SimToggle: {
            p.setPen(penOf("#0284C7", 1.9));
            p.setBrush(QColor("#E0F2FE"));
            p.drawEllipse(QPointF(12, 12), 8, 8);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#EF4444"));
            p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
            break;
        }
        case RibbonIconId::SimStepLayer:
        case RibbonIconId::SimStepBlock: {
            const char* col = (id == RibbonIconId::SimStepLayer) ? "#0284C7" : "#7C3AED";
            p.setPen(penOf(col, 1.8));
            p.setBrush(QColor(col));
            QPolygonF tri;
            tri << QPointF(5, 6) << QPointF(14, 12) << QPointF(5, 18);
            p.drawPolygon(tri);
            p.setPen(penOf(col, 2.4));
            p.drawLine(QPointF(17.5, 6), QPointF(17.5, 18));
            break;
        }
        case RibbonIconId::LogPanel: {
            p.setPen(penOf("#1E293B", 1.8));
            p.setBrush(QColor("#0F172A"));
            p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p.setPen(penOf("#4ADE80", 1.8));
            p.drawLine(QPointF(6, 9), QPointF(13, 9));
            p.setPen(penOf("#38BDF8", 1.8));
            p.drawLine(QPointF(6, 13), QPointF(17, 13));
            p.setPen(penOf("#FBBF24", 1.8));
            p.drawLine(QPointF(6, 17), QPointF(11, 17));
            break;
        }
        case RibbonIconId::ProjectExplorer:
        case RibbonIconId::MachineTelemetry:
        case RibbonIconId::TelemetryHud:
        case RibbonIconId::ThermalLegend:
        case RibbonIconId::StatusBar: {
            const char* col = (id == RibbonIconId::ThermalLegend) ? "#EC4899"
                            : (id == RibbonIconId::TelemetryHud) ? "#0284C7"
                            : "#334155";
            p.setPen(penOf(col, 1.8));
            p.setBrush(QColor("#F8FAFC"));
            p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p.drawLine(QPointF(9, 4), QPointF(9, 20));
            break;
        }
        case RibbonIconId::FullScreen:
        case RibbonIconId::CameraFit: {
            p.setPen(penOf("#1D4ED8", 2.0));
            p.drawLine(QPointF(4, 9), QPointF(4, 4));   p.drawLine(QPointF(4, 4), QPointF(9, 4));
            p.drawLine(QPointF(15, 4), QPointF(20, 4)); p.drawLine(QPointF(20, 4), QPointF(20, 9));
            p.drawLine(QPointF(4, 15), QPointF(4, 20)); p.drawLine(QPointF(4, 20), QPointF(9, 20));
            p.drawLine(QPointF(15, 20), QPointF(20, 20)); p.drawLine(QPointF(20, 20), QPointF(20, 15));
            break;
        }
        case RibbonIconId::CameraIso:
        case RibbonIconId::Strata3D:
        case RibbonIconId::Wireframe3D: {
            const bool filled = (id != RibbonIconId::Wireframe3D);
            p.setPen(penOf("#0369A1", 1.8));
            p.setBrush(filled ? QColor("#BAE6FD") : Qt::NoBrush);
            QPolygonF top;
            top << QPointF(12, 3) << QPointF(20, 7.5) << QPointF(12, 12) << QPointF(4, 7.5);
            p.drawPolygon(top);
            p.setBrush(filled ? QColor("#7DD3FC") : Qt::NoBrush);
            QPolygonF left;
            left << QPointF(4, 7.5) << QPointF(12, 12) << QPointF(12, 21) << QPointF(4, 16.5);
            p.drawPolygon(left);
            p.setBrush(filled ? QColor("#38BDF8") : Qt::NoBrush);
            QPolygonF right;
            right << QPointF(20, 7.5) << QPointF(12, 12) << QPointF(12, 21) << QPointF(20, 16.5);
            p.drawPolygon(right);
            break;
        }
        case RibbonIconId::CameraTop:
        case RibbonIconId::CameraFront:
        case RibbonIconId::CameraSide:
        case RibbonIconId::CameraReset: {
            p.setPen(penOf("#334155", 1.8));
            p.setBrush(QColor("#E2E8F0"));
            p.drawRoundedRect(QRectF(5, 5, 14, 14), 2, 2);
            p.setPen(penOf("#2563EB", 2.0));
            p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
            break;
        }
        case RibbonIconId::LaserDot: {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 85, 0, 90));
            p.drawEllipse(QPointF(12, 12), 8, 8);
            p.setBrush(QColor("#EF4444"));
            p.drawEllipse(QPointF(12, 12), 4.2, 4.2);
            break;
        }
        case RibbonIconId::JumpPath:
        case RibbonIconId::Supports:
        case RibbonIconId::GhostPreview: {
            p.setPen(QPen(QColor("#0284C7"), 2.0, Qt::DashLine));
            p.drawLine(QPointF(4, 18), QPointF(20, 6));
            break;
        }
        case RibbonIconId::HelpDocs:
        case RibbonIconId::CheckUpdates:
        case RibbonIconId::AboutInfo:
        default: {
            p.setPen(penOf("#1D4ED8", 1.9));
            p.setBrush(QColor("#DBEAFE"));
            p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
            p.setPen(penOf("#1E3A8A", 2.2));
            p.drawLine(QPointF(12, 11), QPointF(12, 16.5));
            p.drawPoint(QPointF(12, 7.8));
            break;
        }
    }

    return pm;
}

} // namespace

QIcon icon(RibbonIconId id, int sizePx) {
    QIcon ic;
    ic.addPixmap(drawPixmap(id, sizePx));
    ic.addPixmap(drawPixmap(id, sizePx * 2));
    return ic;
}

} // namespace RibbonIcons
