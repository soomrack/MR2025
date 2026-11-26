#ifndef OBJECTDETECTOR_H
#define OBJECTDETECTOR_H

#include <QImage>
#include <QString>
#include <QStringList>
#include <vector>
#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

class ObjectDetector {
public:
    struct Detection {
        int         classId    = -1;
        QString     className;
        float       confidence = 0.0f;
        cv::Rect    bbox;
        cv::Point2f center;
        float       areaRatio  = 0.0f;
        float       errorX     = 0.0f;
    };

    ObjectDetector();
    ~ObjectDetector();

    bool    isLoaded() const { return loaded_; }
    QString modelDescription() const { return modelDesc_; }

    bool loadModel(const QString& weightsPath,
                   const QString& configPath,
                   const QString& classesPath = QString());
    void unload();

    std::vector<Detection> detect(const QImage& frame, float confThreshold = 0.5f);

    bool findBest(const QImage& frame,
                  const QString& targetClass,
                  Detection& out,
                  float confThreshold = 0.5f);

    QStringList classes() const { return classes_; }

    static void drawOverlay(QImage& img,
                            const std::vector<Detection>& dets,
                            const QString& highlight = QString());

    static void drawGuides(QImage& img, float deadbandFrac,
                           const QString& statusText = QString());

    static QStringList defaultClasses();

private:
    cv::dnn::Net net_;
    QStringList  classes_;
    QString      modelDesc_;
    bool         loaded_    = false;
    int          inputSize_ = 300;
};

#endif