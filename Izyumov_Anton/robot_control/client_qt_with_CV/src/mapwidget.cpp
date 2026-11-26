#include "mapwidget.h"
#include <QPainter>
#include <QMutexLocker>
#include <QMouseEvent>
#include <QWheelEvent>
#include <cmath>
#include <algorithm>

MapWidget::MapWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setStyleSheet("background-color: #101010;");
    setCursor(Qt::CrossCursor);
    setFocusPolicy(Qt::StrongFocus);

    // zoom_ = пикселей на клетку карты (res_mm_ = мм на клетку).
    // 6.0 → 1 м = 120 пикселей, робот 20 см ≈ 24 пикселя.
    // Было 2.0 — сетка визуально была слишком мелкой, оператор
    // не мог точно ткнуть цель.
    zoom_ = 6.0f;
}

void MapWidget::clearMap() {
    QMutexLocker lk(&mutex_);
    cells_.clear();  dist_.clear();
    buffer_occ_.clear(); buffer_dist_.clear();
    pos_occ_ = pos_dist_ = 0;
    has_dist_ = false;
    W_ = H_ = 0;
    path_.clear();
    image_ = QImage();
    image_dirty_ = true;
    follow_robot_ = true;
    view_offset_  = QPoint(0, 0);
    update();
}

void MapWidget::setMapMeta(int W, int H, int res_mm, int ox_mm, int oy_mm) {
    QMutexLocker lk(&mutex_);
    W_ = W; H_ = H; res_mm_ = res_mm; ox_mm_ = ox_mm; oy_mm_ = oy_mm;

    buffer_occ_.assign((size_t)W * H, 50);
    pos_occ_ = 0;

    buffer_dist_.assign((size_t)W * H * 2, 0);
    pos_dist_ = 0;
    has_dist_ = false;

    if (cells_.size() != buffer_occ_.size()) {
        cells_ = buffer_occ_;
        dist_.assign((size_t)W * H, 0);
        image_dirty_ = true;
        if (follow_robot_ && have_pose_) centerOnRobotLocked();
        update();
    }
}

void MapWidget::appendOccChunk(const QByteArray& raw) {
    QMutexLocker lk(&mutex_);
    if (buffer_occ_.empty()) return;
    for (int i = 0; i < raw.size() && pos_occ_ < buffer_occ_.size(); ++i)
        buffer_occ_[pos_occ_++] = (uint8_t)raw[i];
}

void MapWidget::appendDistChunk(const QByteArray& raw) {
    QMutexLocker lk(&mutex_);
    if (buffer_dist_.empty()) return;
    for (int i = 0; i < raw.size() && pos_dist_ < buffer_dist_.size(); ++i)
        buffer_dist_[pos_dist_++] = (uint8_t)raw[i];
    has_dist_ = true;
}

void MapWidget::commitMap() {
    QMutexLocker lk(&mutex_);
    if (buffer_occ_.empty()) return;

    cells_ = buffer_occ_;

    dist_.assign(cells_.size(), 0);
    if (has_dist_ && !buffer_dist_.empty()) {
        const size_t n = std::min(cells_.size(), buffer_dist_.size() / 2);
        for (size_t i = 0; i < n; ++i) {
            dist_[i] = (uint16_t)buffer_dist_[i*2] |
                       ((uint16_t)buffer_dist_[i*2 + 1] << 8);
        }
    }

    image_dirty_ = true;
    update();
}

void MapWidget::setFollowRobot(bool on) {
    QMutexLocker lk(&mutex_);
    follow_robot_ = on;
    if (on && have_pose_) centerOnRobotLocked();
    update();
}

void MapWidget::centerOnRobotLocked() {
    if (W_ <= 0 || H_ <= 0) return;
    const float k  = zoom_;
    const float gx = (px_mm_ - ox_mm_) / (float)res_mm_;
    const float gy = (py_mm_ - oy_mm_) / (float)res_mm_;
    view_offset_.setX(-(int)((gx - W_ / 2.0f) * k));
    view_offset_.setY( (int)((gy - H_ / 2.0f) * k));
}

void MapWidget::setPose(int x_mm, int y_mm, int yaw_cdeg) {
    QMutexLocker lk(&mutex_);
    px_mm_ = x_mm; py_mm_ = y_mm; pyaw_cdeg_ = yaw_cdeg;
    have_pose_ = true;
    if (follow_robot_) centerOnRobotLocked();
    update();
}

void MapWidget::setPath(const std::vector<std::pair<int,int>>& path_mm) {
    QMutexLocker lk(&mutex_);
    path_ = path_mm;
    update();
}

static inline QRgb colorForCell(uint8_t occ, uint16_t dist_mm) {
    if (occ < 30) return qRgb(20, 20, 20);
    if (occ < 55) return qRgb(55, 55, 55);
    if (dist_mm == 0) return qRgb(220, 220, 220);
    float t = std::min(1.0f, dist_mm / 8000.0f);
    int hue = (int)(t * 240.0f);
    QColor c = QColor::fromHsv(hue, 230, 240);
    return qRgb(c.red(), c.green(), c.blue());
}

void MapWidget::rebuildImage() {
    if (W_ <= 0 || H_ <= 0) return;
    image_ = QImage(W_, H_, QImage::Format_RGB32);
    for (int y = 0; y < H_; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(image_.scanLine(y));
        for (int x = 0; x < W_; ++x) {
            const size_t i = (size_t)y * W_ + x;
            const uint8_t  occ  = cells_[i];
            const uint16_t dist = (i < dist_.size()) ? dist_[i] : 0;
            row[x] = colorForCell(occ, dist);
        }
    }
    image_dirty_ = false;
}

QPointF MapWidget::worldToScreen(float x_mm, float y_mm,
                                 int cx, int cy, float k) const {
    const float gx = (x_mm - ox_mm_) / (float)res_mm_;
    const float gy = (y_mm - oy_mm_) / (float)res_mm_;
    const float sx = cx + (gx - W_ / 2.0f) * k;
    const float sy = cy - (gy - H_ / 2.0f) * k;
    return QPointF(sx, sy);
}

void MapWidget::screenToWorld(const QPoint& pix,
                              int cx, int cy, float k,
                              int& x_mm, int& y_mm) const {
    const float gx = (pix.x() - cx) / k + W_ / 2.0f;
    const float gy = -(pix.y() - cy) / k + H_ / 2.0f;
    x_mm = ox_mm_ + (int)(gx * res_mm_);
    y_mm = oy_mm_ + (int)(gy * res_mm_);
}

void MapWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(16, 16, 16));

    QMutexLocker lk(&mutex_);
    if (image_dirty_) rebuildImage();
    if (image_.isNull()) {
        p.setPen(Qt::white);
        p.drawText(rect(), Qt::AlignCenter,
                   "Карта не получена.\nНажмите «Запрос карты».");
        return;
    }

    const float k = zoom_;
    const int cx = width()  / 2 + view_offset_.x();
    const int cy = height() / 2 + view_offset_.y();

    // Карта с инверсией Y.
    p.save();
    p.translate(cx, cy);
    p.scale(k, -k);
    p.translate(-W_ / 2.0, -H_ / 2.0);
    p.drawImage(QPointF(0, 0), image_);
    p.restore();

    // Сетка: мелкая 10 см, крупная 50 см.
    const int STEP_MINOR_MM = 100;
    const int STEP_MAJOR_MM = 500;
    const float pxPerMinor = k * (STEP_MINOR_MM / (float)res_mm_);

    if (pxPerMinor > 6.0f) {
        p.setPen(QPen(QColor(45, 45, 45), 1, Qt::DotLine));
        for (int x_mm = ox_mm_; x_mm <= ox_mm_ + W_ * res_mm_; x_mm += STEP_MINOR_MM) {
            const float gx = (x_mm - ox_mm_) / (float)res_mm_;
            const float sx = cx + (gx - W_ / 2.0f) * k;
            p.drawLine(QPointF(sx, 0), QPointF(sx, height()));
        }
        for (int y_mm = oy_mm_; y_mm <= oy_mm_ + H_ * res_mm_; y_mm += STEP_MINOR_MM) {
            const float gy = (y_mm - oy_mm_) / (float)res_mm_;
            const float sy = cy - (gy - H_ / 2.0f) * k;
            p.drawLine(QPointF(0, sy), QPointF(width(), sy));
        }
    }

    p.setPen(QPen(QColor(90, 90, 90), 1, Qt::SolidLine));
    for (int x_mm = ox_mm_; x_mm <= ox_mm_ + W_ * res_mm_; x_mm += STEP_MAJOR_MM) {
        const float gx = (x_mm - ox_mm_) / (float)res_mm_;
        const float sx = cx + (gx - W_ / 2.0f) * k;
        p.drawLine(QPointF(sx, 0), QPointF(sx, height()));
    }
    for (int y_mm = oy_mm_; y_mm <= oy_mm_ + H_ * res_mm_; y_mm += STEP_MAJOR_MM) {
        const float gy = (y_mm - oy_mm_) / (float)res_mm_;
        const float sy = cy - (gy - H_ / 2.0f) * k;
        p.drawLine(QPointF(0, sy), QPointF(width(), sy));
    }

    // Оси X (красная) и Y (зелёная).
    {
        QPointF origin = worldToScreen(0.0f,   0.0f,   cx, cy, k);
        QPointF axisX  = worldToScreen(300.0f, 0.0f,   cx, cy, k);
        QPointF axisY  = worldToScreen(0.0f,   300.0f, cx, cy, k);
        p.setPen(QPen(QColor(220, 60, 60), 2));
        p.drawLine(origin, axisX);
        p.setPen(QPen(QColor(60, 220, 60), 2));
        p.drawLine(origin, axisY);
    }

    // Планируемый путь — полилиния с тёмной обводкой.
    if (!path_.empty()) {
        QPolygonF poly;
        poly.reserve((int)path_.size());
        for (auto& w : path_) {
            poly << worldToScreen((float)w.first, (float)w.second, cx, cy, k);
        }
        p.setPen(QPen(QColor(0, 0, 0, 180), 5));
        p.drawPolyline(poly);
        p.setPen(QPen(QColor(80, 220, 255), 3));
        p.drawPolyline(poly);

        if (!poly.isEmpty()) {
            QPointF goal = poly.last();
            p.setPen(QPen(QColor(255, 80, 80), 2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(goal, 8, 8);
            p.drawLine(goal + QPointF(-12, 0), goal + QPointF(12, 0));
            p.drawLine(goal + QPointF(0, -12), goal + QPointF(0, 12));
        }
    }

    // Робот.
    if (have_pose_) {
        QPointF c = worldToScreen((float)px_mm_, (float)py_mm_, cx, cy, k);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 220, 0));
        p.drawEllipse(c, 6, 6);

        const float th = pyaw_cdeg_ * 0.01f * (float)M_PI / 180.0f;
        QPointF tip(c.x() + std::cos(th) * 18,
                    c.y() - std::sin(th) * 18);
        p.setPen(QPen(QColor(255, 220, 0), 3));
        p.drawLine(c, tip);
    }

    // Легенда дальности.
    {
        const int boxX = width() - 220;
        const int boxY = 12;
        const int boxW = 200;
        const int boxH = 30;
        p.fillRect(boxX - 4, boxY - 4, boxW + 8, boxH + 8,
                   QColor(0, 0, 0, 160));

        for (int i = 0; i < boxW; ++i) {
            float t = i / (float)(boxW - 1);
            int hue = (int)(t * 240.0f);
            QColor c = QColor::fromHsv(hue, 230, 240);
            p.setPen(c);
            p.drawLine(boxX + i, boxY, boxX + i, boxY + boxH);
        }
        p.setPen(QColor(220, 220, 220));
        p.drawText(boxX,             boxY + boxH + 14, "0 м");
        p.drawText(boxX + boxW/2 - 8, boxY + boxH + 14, "4 м");
        p.drawText(boxX + boxW - 24, boxY + boxH + 14, "8 м");
    }

    p.setPen(QColor(120, 120, 120));
    p.drawText(8, height() - 8, "ЛКМ — цель, ПКМ — панорама, колесо — зум");
}

void MapWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::RightButton) {
        dragging_  = true;
        last_drag_ = e->pos();
        return;
    }
    if (e->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(e);
        return;
    }

    QMutexLocker lk(&mutex_);
    if (image_.isNull()) return;
    const float k = zoom_;
    const int cx = width()  / 2 + view_offset_.x();
    const int cy = height() / 2 + view_offset_.y();

    int wx = 0, wy = 0;
    screenToWorld(e->pos(), cx, cy, k, wx, wy);
    emit goalPicked(wx, wy);
}

void MapWidget::mouseMoveEvent(QMouseEvent* e) {
    if (!dragging_) return;
    QPoint d = e->pos() - last_drag_;
    last_drag_ = e->pos();

    QMutexLocker lk(&mutex_);
    view_offset_ += d;
    follow_robot_ = false;
    update();
}

void MapWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::RightButton) dragging_ = false;
}

void MapWidget::wheelEvent(QWheelEvent* e) {
    const float delta = e->angleDelta().y() / 120.0f;
    QMutexLocker lk(&mutex_);
    zoom_ *= std::pow(1.15f, delta);
    zoom_ = std::max(0.3f, std::min(30.0f, zoom_));
    if (follow_robot_ && have_pose_) centerOnRobotLocked();
    update();
}