#ifndef STICKERDETECTOR_H
#define STICKERDETECTOR_H

#include <QImage>
#include <QColor>
#include <opencv2/core.hpp>

struct StickerInfo {
    bool        found      = false;
    cv::Point2f center;
    float       area       = 0.0f;
    float       areaRatio  = 0.0f;
    float       fillRatio  = 0.0f;
    float       errorX     = 0.0f;
    cv::Rect    bbox;
    int         maskPixels = 0;
};

class StickerDetector {
public:
    StickerDetector();

    StickerInfo detect(const QImage& frame);

    static void drawDebugOverlay(QImage& img, const StickerInfo& info,
                                 float deadbandFrac,
                                 int hueCenter, int hueTol,
                                 int minSat, int minVal, float minArea);

    void setHsv(int hueCenter, int hueTol, int minSat, int minVal) {
        hueCenter_ = hueCenter; hueTol_ = hueTol;
        minSat_ = minSat; minVal_ = minVal;
    }
    void setMinArea(float px) { minArea_ = px; }
    void setMinFillRatio(float r) { minFillRatio_ = r; }
    void setMaxAspect(float r) { maxAspect_ = r; }

    void pickFromColor(const QColor& color);
    void resetToDefault();

    enum class Preset {
        Yellow, Orange, Red, Green, Cyan, Blue, Purple
    };
    void setPreset(Preset p);

    int   hueCenter()    const { return hueCenter_; }
    int   hueTol()       const { return hueTol_; }
    int   minSat()       const { return minSat_; }
    int   minVal()       const { return minVal_; }
    float minArea()      const { return minArea_; }
    float minFillRatio() const { return minFillRatio_; }
    float maxAspect()    const { return maxAspect_; }

    QColor representativeColor() const;
    QImage lastMaskImage() const;
    int    frameCounter() const { return framesSeen_; }

private:
    int   hueCenter_    = 110;
    int   hueTol_       = 20;
    int   minSat_       = 100;
    int   minVal_       = 80;
    float minArea_      = 120.0f;
    float minFillRatio_ = 0.55f;
    float maxAspect_    = 3.0f;

    cv::Mat lastMask_;
    int     framesSeen_ = 0;
};

#endif