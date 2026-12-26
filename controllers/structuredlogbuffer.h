#pragma once
// ============================================================================
// structuredlogbuffer.h - Bounded, batched UI log queue (non-freezing).
// ============================================================================
// Worker threads call enqueue() (thread-safe) to emit high-rate structured log
// lines. A QTimer on the GUI thread drains the queue in 50-100 ms batches and
// emits linesReady(), so the Qt event loop stays responsive and memory stays
// bounded even for builds with tens of thousands of scan blocks.
// ============================================================================

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <deque>
#include <mutex>

class StructuredLogBuffer : public QObject {
    Q_OBJECT

public:
    explicit StructuredLogBuffer(QObject* parent = nullptr);
    ~StructuredLogBuffer() override;

    void setFlushIntervalMs(int ms);
    void setMaxQueuedLines(int n);

public slots:
    // Thread-safe: callable from any worker thread.
    void enqueue(const QString& message);
    void flushNow();

signals:
    // Emitted on the GUI thread with a batch of lines ready to append.
    void linesReady(const QStringList& lines);

private slots:
    void onFlushTimer();

private:
    std::mutex mMutex;
    std::deque<QString> mQueue;
    int mMaxQueued = 2000;
    QTimer mFlushTimer;
};
