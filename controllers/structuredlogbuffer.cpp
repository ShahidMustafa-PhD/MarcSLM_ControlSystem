#include "structuredlogbuffer.h"

StructuredLogBuffer::StructuredLogBuffer(QObject* parent)
    : QObject(parent) {
    mFlushTimer.setInterval(75);
    connect(&mFlushTimer, &QTimer::timeout, this, &StructuredLogBuffer::onFlushTimer);
    mFlushTimer.start();
}

StructuredLogBuffer::~StructuredLogBuffer() {
    mFlushTimer.stop();
}

void StructuredLogBuffer::setFlushIntervalMs(int ms) {
    mFlushTimer.setInterval(ms < 20 ? 20 : ms);
}

void StructuredLogBuffer::setMaxQueuedLines(int n) {
    std::lock_guard<std::mutex> lock(mMutex);
    mMaxQueued = n < 100 ? 100 : n;
    while (static_cast<int>(mQueue.size()) > mMaxQueued) {
        mQueue.pop_front();
    }
}

void StructuredLogBuffer::enqueue(const QString& message) {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mQueue.push_back(message);
        while (static_cast<int>(mQueue.size()) > mMaxQueued) {
            mQueue.pop_front();
        }
    }
}

void StructuredLogBuffer::flushNow() {
    onFlushTimer();
}

void StructuredLogBuffer::onFlushTimer() {
    QStringList batch;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mQueue.empty()) {
            return;
        }
        batch.reserve(static_cast<int>(mQueue.size()));
        while (!mQueue.empty()) {
            batch.append(mQueue.front());
            mQueue.pop_front();
        }
    }

    emit linesReady(batch);
}
