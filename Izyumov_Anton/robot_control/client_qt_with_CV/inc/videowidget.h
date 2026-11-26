#ifndef VIDEOWIDGET_H
#define VIDEOWIDGET_H

#include <QWidget>
#include <QImage>
#include <QMutex>
#include <QPoint>

class VideoWidget : public QWidget {
    Q_OBJECT
public:
    explicit VideoWidget(QWidget* parent = nullptr);

    void setFrame(const QImage& frame);

    QPoint mapToImage(const QPoint& widgetPos) const;

signals:
    void pixelPicked(const QPoint& imagePos, const QColor& color);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QImage  frame_;
    mutable QMutex mutex_;
    QRect   lastDrawRect_;
};

#endif