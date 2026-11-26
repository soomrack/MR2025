#ifndef MAPWIDGET_H
#define MAPWIDGET_H

#include <QWidget>
#include <QImage>
#include <QMutex>
#include <QPoint>
#include <QPointF>
#include <vector>
#include <utility>
#include <cstdint>

class MapWidget : public QWidget {
    Q_OBJECT
public:
    explicit MapWidget(QWidget* parent = nullptr);

    void setMapMeta(int W, int H, int res_mm, int ox_mm, int oy_mm);
    void appendOccChunk (const QByteArray& raw);
    void appendDistChunk(const QByteArray& raw);
    void commitMap();
    void setPose(int x_mm, int y_mm, int yaw_cdeg);
    void setPath(const std::vector<std::pair<int,int>>& path_mm);
    void clearMap();

    void setFollowRobot(bool on);

signals:
    void goalPicked(int x_mm, int y_mm);

protected:
    void paintEvent(QPaintEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    void rebuildImage();
    void centerOnRobotLocked();

    QPointF worldToScreen(float x_mm, float y_mm,
                          int cx, int cy, float k) const;
    void    screenToWorld(const QPoint& pix,
                          int cx, int cy, float k,
                          int& x_mm, int& y_mm) const;

    int W_ = 0, H_ = 0, res_mm_ = 50, ox_mm_ = 0, oy_mm_ = 0;
    std::vector<uint8_t>  cells_;
    std::vector<uint16_t> dist_;

    std::vector<uint8_t> buffer_occ_;
    std::vector<uint8_t> buffer_dist_;
    size_t               pos_occ_  = 0;
    size_t               pos_dist_ = 0;
    bool                 has_dist_ = false;

    float zoom_ = 2.0f;
    QPoint view_offset_{0, 0};
    bool   follow_robot_ = true;

    bool   dragging_   = false;
    QPoint last_drag_;

    int  px_mm_ = 0, py_mm_ = 0, pyaw_cdeg_ = 0;
    bool have_pose_ = false;
    std::vector<std::pair<int,int>> path_;

    QImage image_;
    bool image_dirty_ = true;
    mutable QMutex mutex_;
};

#endif