#include "videoreceiver.h"
#include <QMutexLocker>
#include <iostream>

VideoReceiver::VideoReceiver(int port, QObject* parent)
    : QObject(parent), port_(port) {}

VideoReceiver::~VideoReceiver() { stop(); }

GstFlowReturn VideoReceiver::onNewSample(GstAppSink* sink, gpointer user_data) {
    auto* self = static_cast<VideoReceiver*>(user_data);

    GstSample* sample = gst_app_sink_pull_sample(sink);
    if (!sample) return GST_FLOW_ERROR;

    GstBuffer* buffer = gst_sample_get_buffer(sample);
    GstCaps*   caps   = gst_sample_get_caps(sample);

    if (buffer && caps) {
        GstMapInfo map;
        if (gst_buffer_map(buffer, &map, GST_MAP_READ)) {
            GstStructure* s = gst_caps_get_structure(caps, 0);
            int w = 0, h = 0;
            gst_structure_get_int(s, "width",  &w);
            gst_structure_get_int(s, "height", &h);

            if (w > 0 && h > 0) {
                QImage view(map.data, w, h, w * 3, QImage::Format_RGB888);
                QImage copy = view.copy();
                {
                    QMutexLocker lk(&self->frame_mutex_);
                    self->latest_frame_ = copy;
                    self->has_new_frame_.store(true, std::memory_order_release);
                }
            }
            gst_buffer_unmap(buffer, &map);
        }
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}

bool VideoReceiver::fetchLatestFrame(QImage& out) {
    if (!has_new_frame_.exchange(false, std::memory_order_acq_rel))
        return false;
    QMutexLocker lk(&frame_mutex_);
    out = latest_frame_;
    return true;
}

bool VideoReceiver::start() {
    if (running_) return true;

    std::string desc =
        "udpsrc port=" + std::to_string(port_) +
        " caps=\"application/x-rtp,media=video,clock-rate=90000,"
        "encoding-name=H264,payload=96\" ! "
        "rtpjitterbuffer latency=10 drop-on-latency=true ! "
        "rtph264depay ! h264parse ! avdec_h264 ! "
        "videoconvert ! "
        "video/x-raw,format=RGB ! "
        "appsink name=sink emit-signals=true sync=false "
        "max-buffers=1 drop=true";

    GError* err = nullptr;
    pipeline_ = gst_parse_launch(desc.c_str(), &err);
    if (!pipeline_ || err) {
        std::cerr << "[Video] pipeline error: "
                  << (err ? err->message : "?") << std::endl;
        if (err) g_error_free(err);
        if (pipeline_) { gst_object_unref(pipeline_); pipeline_ = nullptr; }
        return false;
    }

    appsink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
    if (!appsink_) {
        std::cerr << "[Video] cannot find appsink" << std::endl;
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
        return false;
    }

    GstAppSinkCallbacks cbs = {};
    cbs.new_sample = &VideoReceiver::onNewSample;
    gst_app_sink_set_callbacks(GST_APP_SINK(appsink_), &cbs, this, nullptr);

    loop_ = g_main_loop_new(nullptr, FALSE);
    loop_thread_ = std::thread([this]() {
        gst_element_set_state(pipeline_, GST_STATE_PLAYING);
        g_main_loop_run(loop_);
    });

    running_ = true;
    std::cout << "[Video] listening UDP " << port_ << std::endl;
    return true;
}

void VideoReceiver::stop() {
    if (!running_) return;
    running_ = false;

    if (loop_) {
        g_main_loop_quit(loop_);
        if (loop_thread_.joinable()) loop_thread_.join();
        g_main_loop_unref(loop_);
        loop_ = nullptr;
    }
    if (pipeline_) {
        gst_element_set_state(pipeline_, GST_STATE_NULL);
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
    }
    if (appsink_) {
        gst_object_unref(appsink_);
        appsink_ = nullptr;
    }
    std::cout << "[Video] stopped" << std::endl;
}