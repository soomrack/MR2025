#include "videowidget.h"
#include <QPainter>
#include <QMutexLocker>
#include <QMouseEvent>

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAutoFillBackground(false);
    setStyleSheet("background-color: black;");
    setCursor(Qt::CrossCursor);
}

void VideoWidget::setFrame(const QImage& frame) {
    QMutexLocker lock(&mutex_);
    frame_ = frame;
    update();
}

QPoint VideoWidget::mapToImage(const QPoint& widgetPos) const {
    QMutexLocker lock(&mutex_);
    if (frame_.isNull()) return QPoint(-1, -1);
    if (!lastDrawRect_.contains(widgetPos)) return QPoint(-1, -1);

    const float sx = static_cast<float>(frame_.width())  / lastDrawRect_.width();
    const float sy = static_cast<float>(frame_.height()) / lastDrawRect_.height();

    int ix = static_cast<int>((widgetPos.x() - lastDrawRect_.x()) * sx);
    int iy = static_cast<int>((widgetPos.y() - lastDrawRect_.y()) * sy);

    if (ix < 0 || ix >= frame_.width() || iy < 0 || iy >= frame_.height())
        return QPoint(-1, -1);
    return QPoint(ix, iy);
}

void VideoWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);

    QMutexLocker lock(&mutex_);
    if (frame_.isNull()) { lastDrawRect_ = {}; return; }

    QSize scaled = frame_.size().scaled(size(), Qt::KeepAspectRatio);
    int x = (width()  - scaled.width())  / 2;
    int y = (height() - scaled.height()) / 2;
    lastDrawRect_ = QRect(x, y, scaled.width(), scaled.height());
    p.drawImage(lastDrawRect_, frame_);
}

void VideoWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }

    const QPoint widgetPos = event->pos();
    const QPoint imgPos = mapToImage(widgetPos);
    if (imgPos.x() < 0) return;

    QColor color;
    {
        QMutexLocker lock(&mutex_);
        if (frame_.isNull()) return;
        color = frame_.pixelColor(imgPos);
    }
    emit pixelPicked(imgPos, color);
}