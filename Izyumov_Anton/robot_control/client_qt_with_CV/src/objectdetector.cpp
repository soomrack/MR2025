#include "objectdetector.h"
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QPainter>
#include <QFont>
#include <QFontMetrics>
#include <opencv2/imgproc.hpp>
#include <algorithm>

QStringList ObjectDetector::defaultClasses() {
    return {
        "background", "aeroplane", "bicycle", "bird", "boat", "bottle",
        "bus", "car", "cat", "chair", "cow", "diningtable", "dog",
        "horse", "motorbike", "person", "pottedplant", "sheep", "sofa",
        "train", "tvmonitor"
    };
}

ObjectDetector::ObjectDetector() {}
ObjectDetector::~ObjectDetector() {}

bool ObjectDetector::loadModel(const QString& weightsPath,
                               const QString& configPath,
                               const QString& classesPath) {
    try {
        net_ = cv::dnn::readNetFromCaffe(configPath.toStdString(),
                                         weightsPath.toStdString());
    } catch (const cv::Exception&) {
        try {
            net_ = cv::dnn::readNetFromONNX(weightsPath.toStdString());
        } catch (...) {
            loaded_ = false;
            return false;
        }
    }
    if (net_.empty()) { loaded_ = false; return false; }

    net_.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    net_.setPreferableTarget (cv::dnn::DNN_TARGET_CPU);

    classes_ = defaultClasses();
    if (!classesPath.isEmpty()) {
        QFile f(classesPath);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QStringList list;
            QTextStream ts(&f);
            while (!ts.atEnd()) {
                QString line = ts.readLine().trimmed();
                if (!line.isEmpty()) list.append(line);
            }
            if (!list.isEmpty()) classes_ = list;
        }
    }

    modelDesc_ = QFileInfo(weightsPath).fileName();
    loaded_    = true;
    return true;
}

void ObjectDetector::unload() {
    net_ = cv::dnn::Net();
    loaded_ = false;
    modelDesc_.clear();
}

std::vector<ObjectDetector::Detection>
ObjectDetector::detect(const QImage& frame, float confThreshold) {
    std::vector<Detection> results;
    if (!loaded_ || frame.isNull() || frame.width() < 16 || frame.height() < 16)
        return results;

    QImage rgb = frame;
    if (rgb.format() != QImage::Format_RGB888)
        rgb = rgb.convertToFormat(QImage::Format_RGB888);

    cv::Mat img(rgb.height(), rgb.width(), CV_8UC3,
                const_cast<uchar*>(rgb.constBits()),
                static_cast<size_t>(rgb.bytesPerLine()));

    const int W = img.cols;
    const int H = img.rows;

    cv::Mat blob;
    cv::dnn::blobFromImage(img, blob, 0.007843,
                           cv::Size(inputSize_, inputSize_),
                           cv::Scalar(127.5, 127.5, 127.5),
                           /*swapRB=*/true, /*crop=*/false);
    net_.setInput(blob);
    cv::Mat out = net_.forward();

    if (out.dims == 4 && out.size[3] == 7) {
        const int n = out.size[2];
        const float* data = reinterpret_cast<const float*>(out.data);
        for (int i = 0; i < n; ++i) {
            const float* row = data + i * 7;
            const float conf = row[2];
            if (conf < confThreshold) continue;
            const int cls = static_cast<int>(row[1]);

            float x1 = row[3] * W, y1 = row[4] * H;
            float x2 = row[5] * W, y2 = row[6] * H;
            x1 = std::max(0.0f, std::min(x1, (float)(W - 1)));
            y1 = std::max(0.0f, std::min(y1, (float)(H - 1)));
            x2 = std::max(0.0f, std::min(x2, (float)(W - 1)));
            y2 = std::max(0.0f, std::min(y2, (float)(H - 1)));
            if (x2 <= x1 || y2 <= y1) continue;

            Detection d;
            d.classId    = cls;
            d.className  = (cls >= 0 && cls < classes_.size())
                           ? classes_[cls]
                           : QString("class_%1").arg(cls);
            d.confidence = conf;
            d.bbox       = cv::Rect(cv::Point((int)x1, (int)y1),
                                    cv::Point((int)x2, (int)y2));
            d.center     = cv::Point2f((x1 + x2) * 0.5f, (y1 + y2) * 0.5f);
            d.areaRatio  = ((x2 - x1) * (y2 - y1)) / (float)(W * H);
            d.errorX     = (d.center.x - W * 0.5f) / (W * 0.5f);
            results.push_back(d);
        }
    }
    return results;
}

bool ObjectDetector::findBest(const QImage& frame,
                              const QString& targetClass,
                              Detection& out,
                              float confThreshold) {
    auto dets = detect(frame, confThreshold);
    bool found = false;
    Detection best;
    for (const auto& d : dets) {
        if (d.className.compare(targetClass, Qt::CaseInsensitive) != 0)
            continue;
        if (!found || d.confidence > best.confidence) {
            best  = d;
            found = true;
        }
    }
    if (found) out = best;
    return found;
}

void ObjectDetector::drawOverlay(QImage& img,
                                 const std::vector<Detection>& dets,
                                 const QString& highlight) {
    if (img.isNull()) return;
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    QFont f = p.font();
    f.setPointSize(std::max(7, static_cast<int>(10 * (img.height() / 480.0f))));
    f.setBold(true);
    p.setFont(f);
    QFontMetrics fm(f);

    const float s = img.height() / 480.0f;
    const int padX = std::max(4, static_cast<int>(6 * s));
    const int padY = std::max(2, static_cast<int>(3 * s));

    for (const auto& d : dets) {
        const bool hl = !highlight.isEmpty() &&
                        d.className.compare(highlight, Qt::CaseInsensitive) == 0;
        QColor col = hl ? QColor(0, 255, 0) : QColor(255, 180, 0);

        p.setPen(QPen(col, hl ? 3 : 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(d.bbox.x, d.bbox.y, d.bbox.width, d.bbox.height);

        const QString txt = QString("%1 %2%")
            .arg(d.className)
            .arg(d.confidence * 100.0f, 0, 'f', 0);

        QRect tr = fm.boundingRect(txt).adjusted(-padX, -padY, padX, padY);
        tr.moveTopLeft(QPoint(d.bbox.x,
                              std::max(0, d.bbox.y - tr.height())));
        p.setPen(Qt::NoPen);
        p.setBrush(hl ? QColor(0, 128, 0, 220) : QColor(0, 0, 0, 180));
        p.drawRect(tr);
        p.setPen(Qt::white);
        p.drawText(tr, Qt::AlignCenter, txt);
    }
    p.end();
}

void ObjectDetector::drawGuides(QImage& img, float deadbandFrac,
                                const QString& statusText) {
    if (img.isNull()) return;
    const int W = img.width();
    const int H = img.height();

    const float s = H / 480.0f;
    const int fontPt  = std::max(7, static_cast<int>(10 * s));
    const int crossSz = std::max(8, static_cast<int>(15 * s));
    const int padX    = std::max(4, static_cast<int>(8  * s));
    const int padY    = std::max(2, static_cast<int>(4  * s));
    const int originX = std::max(4, static_cast<int>(10 * s));
    const int originY = std::max(4, static_cast<int>(10 * s));

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setPen(QPen(QColor(255, 255, 255, 180), 1, Qt::DashLine));
    p.drawLine(W/2 - crossSz, H/2, W/2 + crossSz, H/2);
    p.drawLine(W/2, H/2 - crossSz, W/2, H/2 + crossSz);

    const int deadPx = static_cast<int>(W * deadbandFrac);
    p.setPen(QPen(QColor(255, 255, 0, 120), 1, Qt::DashLine));
    p.drawLine(W/2 - deadPx, 0, W/2 - deadPx, H);
    p.drawLine(W/2 + deadPx, 0, W/2 + deadPx, H);

    if (!statusText.isEmpty()) {
        QFont f = p.font();
        f.setPointSize(fontPt);
        f.setBold(true);
        p.setFont(f);
        QFontMetrics fm(f);

        QRect tr = fm.boundingRect(statusText).adjusted(-padX, -padY, padX, padY);
        tr.moveTopLeft(QPoint(originX, originY));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 180));
        p.drawRect(tr);
        p.setPen(QColor(120, 255, 120));
        p.drawText(tr, Qt::AlignCenter, statusText);
    }
    p.end();
}