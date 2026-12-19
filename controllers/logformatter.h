#ifndef LOGFORMATTER_H
#define LOGFORMATTER_H

#include <QTextEdit>
#include <QString>
#include <QTime>
#include <QTextCursor>

namespace LogFormatter {

inline void append(QTextEdit* logWidget, const QString& rawMessage) {
    if (!logWidget) {
        return;
    }

    const QString trimmed = rawMessage.trimmed();
    if (trimmed.isEmpty()) {
        logWidget->append(QString());
        return;
    }

    const QString escaped = rawMessage.toHtmlEscaped().replace("\n", "<br/>");
    const QString ts = QTime::currentTime().toString("HH:mm:ss");

    QString color = "#D4D4D4";
    bool bold = false;

    // 1. Critical / Error / Emergency Stop -> Bold Red
    if (rawMessage.contains("EMERGENCY STOP", Qt::CaseInsensitive) ||
        rawMessage.contains("CRITICAL", Qt::CaseInsensitive) ||
        rawMessage.contains("ERROR", Qt::CaseInsensitive) ||
        rawMessage.contains("FAILED", Qt::CaseInsensitive) ||
        rawMessage.contains("Connection Lost", Qt::CaseInsensitive) ||
        rawMessage.contains("Fault=1", Qt::CaseInsensitive) ||
        rawMessage.contains("✗")) {
        color = "#FF5252";
        bold = true;
    }
    // 2. Warnings / Pause / Stopping / Stalled -> Bold Amber/Orange
    else if (rawMessage.contains("WARNING", Qt::CaseInsensitive) ||
             rawMessage.contains("stalled", Qt::CaseInsensitive) ||
             rawMessage.contains("Pause", Qt::CaseInsensitive) ||
             rawMessage.contains("Stopping", Qt::CaseInsensitive) ||
             rawMessage.contains("⚠")) {
        color = "#FFB74D";
        bold = true;
    }
    // 3. Success / Ready / Complete / Sweep Complete -> Bold Green
    else if (rawMessage.contains("COMPLETE", Qt::CaseInsensitive) ||
             rawMessage.contains("COMPLETED", Qt::CaseInsensitive) ||
             rawMessage.contains("successfully", Qt::CaseInsensitive) ||
             rawMessage.contains("ready", Qt::CaseInsensitive) ||
             rawMessage.contains("Sweep #", Qt::CaseInsensitive) ||
             rawMessage.contains("Execution complete", Qt::CaseInsensitive) ||
             rawMessage.contains("✓") ||
             rawMessage.contains("🟢") ||
             rawMessage.contains("✅")) {
        color = "#69F0AE";
        bold = true;
    }
    // 4. PLC / OPC / Layer State Transitions & Motion -> Bold Cyan/Blue
    else if (rawMessage.contains("[PLC]", Qt::CaseSensitive) ||
             rawMessage.contains("[OPC Worker]", Qt::CaseSensitive) ||
             rawMessage.contains("Surfaces_Control", Qt::CaseInsensitive) ||
             rawMessage.contains("Powder fill", Qt::CaseInsensitive) ||
             rawMessage.contains("Requesting OPC", Qt::CaseInsensitive) ||
             rawMessage.contains("Resuming", Qt::CaseInsensitive) ||
             rawMessage.startsWith("Layer ", Qt::CaseInsensitive)) {
        color = "#4FC3F7";
        bold = true;
    }
    // 5. Section Headers & Menu Commands -> Bold Lavender/Purple
    else if (rawMessage.contains("====") ||
             rawMessage.contains("━━━") ||
             rawMessage.contains("INDUSTRIAL SLM") ||
             rawMessage.contains("PRODUCTION SLM") ||
             rawMessage.startsWith("Run ->") ||
             rawMessage.startsWith("File ->") ||
             rawMessage.startsWith("View ->") ||
             rawMessage.startsWith("Edit ->")) {
        color = "#CE93D8";
        bold = true;
    }

    const QString weight = bold ? "font-weight: 700;" : "font-weight: 400;";
    const QString html = QString(
        "<span style='color:#6E7681; font-size:8.5pt;'>[%1]</span> "
        "<span style='color:%2; %3'>%4</span>")
        .arg(ts, color, weight, escaped);

    logWidget->append(html);
}

} // namespace LogFormatter

#endif // LOGFORMATTER_H

