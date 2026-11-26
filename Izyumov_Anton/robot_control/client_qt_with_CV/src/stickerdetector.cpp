#include "stickerdetector.h"
#include <opencv2/imgproc.hpp>
#include <QPainter>
#include <QFontMetrics>
#include <cmath>
#include <algorithm>

StickerDetector::StickerDetector() {}

StickerInfo StickerDetector::detect(const QImage& frame) {
    StickerInfo out;
    if (frame.isNull() || frame.width() < 16 || frame.height() < 16)
        return out;

    framesSeen_++;

    cv::Mat rgb(frame.height(), frame.width(), CV_8UC3,
                const_cast<uchar*>(frame.constBits()),
                static_cast<size_t>(frame.bytesPerLine()));

    cv::Mat hsv;
    cv::cvtColor(rgb, hsv, cv::COLOR_RGB2HSV);

    const int loRaw = hueCenter_ - hueTol_;
    const int hiRaw = hueCenter_ + hueTol_;

    cv::Mat mask;
    if (loRaw < 0) {
        cv::Mat m1, m2;
        cv::inRange(hsv, cv::Scalar(0,   minSat_, minVal_),
                         cv::Scalar(hiRaw, 255, 255), m1);
        cv::inRange(hsv, cv::Scalar(180 + loRaw, minSat_, minVal_),
                         cv::Scalar(180, 255, 255), m2);
        cv::bitwise_or(m1, m2, mask);
    } else if (hiRaw > 180) {
        cv::Mat m1, m2;
        cv::inRange(hsv, cv::Scalar(loRaw, minSat_, minVal_),
                         cv::Scalar(180, 255, 255), m1);
        cv::inRange(hsv, cv::Scalar(0, minSat_, minVal_),
                         cv::Scalar(hiRaw - 180, 255, 255), m2);
        cv::bitwise_or(m1, m2, mask);
    } else {
        cv::inRange(hsv, cv::Scalar(loRaw, minSat_, minVal_),
                         cv::Scalar(hiRaw, 255, 255), mask);
    }

    cv::Mat kernel7 = cv::getStructuringElement(cv::MORPH_ELLIPSE, {7, 7});
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN,  kernel7);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel7);

    lastMask_ = mask.clone();
    out.maskPixels = cv::countNonZero(mask);

    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    const float frameArea = static_cast<float>(frame.width() * frame.height());

    double bestArea = 0.0;
    int    bestIdx  = -1;
    cv::Rect bestRect;

    for (size_t i = 0; i < contours.size(); ++i) {
        const double a = cv::contourArea(contours[i]);
        if (a < minArea_) continue;

        const cv::Rect r = cv::boundingRect(contours[i]);
        const float bboxArea = static_cast<float>(r.width * r.height);
        if (bboxArea <= 0.0f) continue;

        const float fill = static_cast<float>(a / bboxArea);
        if (fill < minFillRatio_) continue;

        const float ar = (r.width > r.height)
                         ? static_cast<float>(r.width) / r.height
                         : static_cast<float>(r.height) / r.width;
        if (ar > maxAspect_) continue;

        if (a > bestArea) {
            bestArea = a;
            bestIdx  = static_cast<int>(i);
            bestRect = r;
        }
    }

    if (bestIdx < 0) return out;

    cv::Moments m = cv::moments(contours[bestIdx]);
    if (m.m00 < 1e-3) return out;

    const float cx = static_cast<float>(m.m10 / m.m00);
    const float cy = static_cast<float>(m.m01 / m.m00);

    const float bboxArea = static_cast<float>(bestRect.width * bestRect.height);

    out.found     = true;
    out.center    = {cx, cy};
    out.bbox      = bestRect;
    out.area      = static_cast<float>(bestArea);
    out.areaRatio = (frameArea > 0) ? static_cast<float>(bestArea / frameArea) : 0.0f;
    out.fillRatio = (bboxArea > 0)  ? static_cast<float>(bestArea / bboxArea)  : 0.0f;
    out.errorX    = (cx - frame.width() * 0.5f) / (frame.width() * 0.5f);
    return out;
}

void StickerDetector::pickFromColor(const QColor& color) {
    int hQt = color.hue();
    if (hQt < 0) hQt = 0;
    int h = hQt / 2;

    const int s = color.saturation();
    const int v = color.value();

    hueCenter_ = h;
    hueTol_    = 15;
    minSat_    = std::max(80, static_cast<int>(s * 0.7f));
    minVal_    = std::max(70, static_cast<int>(v * 0.6f));
}

void StickerDetector::resetToDefault() {
    hueCenter_    = 110;
    hueTol_       = 20;
    minSat_       = 100;
    minVal_       = 80;
    minArea_      = 120.0f;
    minFillRatio_ = 0.55f;
    maxAspect_    = 3.0f;
}

void StickerDetector::setPreset(Preset p) {
    switch (p) {
        case Preset::Yellow: hueCenter_=30;  hueTol_=15; minSat_=140; minVal_=150; break;
        case Preset::Orange: hueCenter_=15;  hueTol_=10; minSat_=160; minVal_=150; break;
        case Preset::Red:    hueCenter_=0;   hueTol_=10; minSat_=140; minVal_=120; break;
        case Preset::Green:  hueCenter_=60;  hueTol_=20; minSat_=120; minVal_=100; break;
        case Preset::Cyan:   hueCenter_=95;  hueTol_=18; minSat_=120; minVal_=120; break;
        case Preset::Blue:   hueCenter_=120; hueTol_=18; minSat_=120; minVal_=100; break;
        case Preset::Purple: hueCenter_=145; hueTol_=18; minSat_=100; minVal_=80;  break;
    }
    minFillRatio_ = 0.55f;
    maxAspect_    = 3.0f;
}

QColor StickerDetector::representativeColor() const {
    QColor c;
    c.setHsv((hueCenter_ * 2) % 360, 200, 220);
    return c;
}

QImage StickerDetector::lastMaskImage() const {
    if (lastMask_.empty()) return QImage();
    QImage img(lastMask_.data,
               lastMask_.cols, lastMask_.rows,
               static_cast<int>(lastMask_.step),
               QImage::Format_Grayscale8);
    return img.copy();
}

void StickerDetector::drawDebugOverlay(QImage& img, const StickerInfo& info,
                                       float deadbandFrac,
                                       int hueCenter, int hueTol,
                                       int minSat, int minVal, float minArea) {
    const int W = img.width();
    const int H = img.height();
    if (W < 16 || H < 16) return;

    const float s = H / 960.0f;
    const int fontPt   = std::max(7,  static_cast<int>(10 * s));
    const int padX     = std::max(4,  static_cast<int>(6  * s));
    const int padY     = std::max(2,  static_cast<int>(3  * s));
    const int topY1    = std::max(4,  static_cast<int>(10 * s));
    const int lineH    = std::max(14, static_cast<int>(24 * s));
    const int crossSz  = std::max(8,  static_cast<int>(15 * s));

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, false);

    p.setPen(QPen(QColor(255, 255, 255, 180), 1, Qt::DashLine));
    p.drawLine(W/2 - crossSz, H/2, W/2 + crossSz, H/2);
    p.drawLine(W/2, H/2 - crossSz, W/2, H/2 + crossSz);

    const int deadPx = static_cast<int>(W * deadbandFrac);
    p.setPen(QPen(QColor(255, 255, 0, 120), 1, Qt::DashLine));
    p.drawLine(W/2 - deadPx, 0, W/2 - deadPx, H);
    p.drawLine(W/2 + deadPx, 0, W/2 + deadPx, H);

    QFont f = p.font();
    f.setPointSize(fontPt);
    f.setBold(true);
    p.setFont(f);

    auto drawBox = [&](const QString& txt, const QColor& col, int topY) {
        QFontMetrics fm(f);
        QRect tr = fm.boundingRect(txt).adjusted(-padX, -padY, padX, padY);
        tr.moveTopLeft(QPoint(topY1, topY));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 170));
        p.drawRect(tr);
        p.setPen(col);
        p.drawText(tr, Qt::AlignCenter, txt);
    };

    {
        QString t = QString("target: H=%1±%2  S≥%3  V≥%4  area≥%5")
                    .arg(hueCenter).arg(hueTol)
                    .arg(minSat).arg(minVal)
                    .arg(static_cast<int>(minArea));
        drawBox(t, QColor(180, 180, 255), topY1);
    }

    if (info.found) {
        p.setPen(QPen(QColor(0, 255, 0), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(info.bbox.x, info.bbox.y, info.bbox.width, info.bbox.height);
        p.setBrush(QColor(0, 255, 0));
        p.drawEllipse(QPointF(info.center.x, info.center.y), 4.0 * s, 4.0 * s);

        QString t = QString("НАЙДЕН: area=%1  ratio=%2  errX=%3  fill=%4")
                    .arg(info.area, 0, 'f', 0)
                    .arg(info.areaRatio, 0, 'f', 3)
                    .arg(info.errorX, 0, 'f', 2)
                    .arg(info.fillRatio, 0, 'f', 2);
        drawBox(t, QColor(0, 255, 0), topY1 + lineH);
    } else {
        QString t = (info.maskPixels == 0)
            ? "НЕ НАЙДЕН: маска пустая (HSV не подходит)"
            : QString("НЕ НАЙДЕН: maskPixels=%1 (форма/площадь не подходят)")
                .arg(info.maskPixels);
        drawBox(t, QColor(255, 80, 80), topY1 + lineH);
    }
    p.end();
}