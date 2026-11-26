#ifndef VIDEORECEIVER_H
#define VIDEORECEIVER_H

#include <QObject>
#include <QImage>
#include <QMutex>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <atomic>
#include <thread>

class VideoReceiver : public QObject {
    Q_OBJECT
public:
    explicit VideoReceiver(int port = 7001, QObject* parent = nullptr);
    ~VideoReceiver() override;

    bool start();
    void stop();
    bool isRunning() const { return running_; }

    bool fetchLatestFrame(QImage& out);

private:
    static GstFlowReturn onNewSample(GstAppSink* sink, gpointer user_data);

    GstElement* pipeline_ = nullptr;
    GstElement* appsink_  = nullptr;
    GMainLoop*  loop_     = nullptr;
    std::thread loop_thread_;
    std::atomic<bool> running_{false};
    int port_;

    QImage            latest_frame_;
    mutable QMutex    frame_mutex_;
    std::atomic<bool> has_new_frame_{false};
};

#endif