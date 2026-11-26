#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QPushButton>
#include <QTextEdit>
#include <QLineEdit>
#include <QSpinBox>
#include <QLabel>
#include <QTimer>
#include <QCheckBox>
#include <QSlider>
#include <QSplitter>
#include <QHash>
#include <QKeyEvent>
#include <QRadioButton>
#include <QComboBox>
#include <QStackedWidget>
#include <QDoubleSpinBox>
#include <QByteArray>
#include <QTabWidget>
#include <memory>
#include <vector>
#include <utility>
#include <opencv2/videoio.hpp>
#include "tcpclient.h"
#include "videoreceiver.h"
#include "videowidget.h"
#include "stickerdetector.h"
#include "autosurvey.h"
#include "objectdetector.h"
#include "mapwidget.h"

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private slots:
    void onConnect();
    void onDisconnect();
    void onPing();
    void onToggleLogging();
    void onManualCollect();
    void onToggleAutoSurvey();
    void onPixelPicked(const QPoint& imagePos, const QColor& color);
    void onHsvSliderChanged();
    void onResetTarget();
    void onPresetClicked();
    void onSwatchClicked();
    void onSaveTarget();
    void onLoadTarget();

    void onAutoParamChanged();
    void onResetAutoParams();
    void onSaveAutoParams();
    void onLoadAutoParams();
    void onVideoTick();

    void onDetectorModeChanged();
    void onLoadModel();
    void onUnloadModel();
    void onTargetClassChanged();

    void onBitrateChanged();
    void onResolutionChanged();

    void onMapRequest();
    void onMapAutoRequest();
    void onMapClear();
    void onSlamToggle(bool on);
    void onMapGoal(int x_mm, int y_mm);

    void onToggleMission();
    void onReconnectTick();

private:
    void setupUI();
    QWidget *buildSensorPanel();
    QWidget *buildLogPanel();
    QWidget *buildTargetPanel();
    QWidget *buildObjectDetectorPanel();
    QWidget *buildAutoParamsPanel();
    QWidget *buildVideoPanel();

    void applyAdvancedMode(bool on);

    void startMissionRecording();
    void stopMissionRecording();

    void appendSystem(const QString& text, const QString& color = QString());
    void appendTelemetry(const QString& text, const QString& color = QString());

    void handleServerMessage(const QString& msg);
    void updateSensorsFromPayload(const QString& payload);
    void processFrame(const QImage& frame);

    void syncTargetWidgetsFromDetector();
    void syncAutoParamsFromSurvey();
    void updateSwatch();

    void performDisconnect(bool graceful);

    QLabel *tempVal_   = nullptr;
    QLabel *humVal_    = nullptr;
    QLabel *distVal_   = nullptr;
    QLabel *blockVal_  = nullptr;
    QLabel *moveVal_   = nullptr;
    QLabel *uptimeVal_ = nullptr;

    VideoWidget *videoWidget_ = nullptr;
    QTextEdit   *logEdit_     = nullptr;
    QTextEdit   *telemEdit_   = nullptr;
    QLineEdit   *ipEdit_      = nullptr;
    QSpinBox    *portSpin_    = nullptr;
    QPushButton *connectBtn_  = nullptr;
    QPushButton *disconnectBtn_ = nullptr;
    QPushButton *btnForward_  = nullptr;
    QPushButton *btnBack_     = nullptr;
    QPushButton *btnLeft_     = nullptr;
    QPushButton *btnRight_    = nullptr;
    QPushButton *btnStop_     = nullptr;
    QPushButton *beepBtn_     = nullptr;
    QPushButton *logBtn_      = nullptr;
    QPushButton *collectBtn_  = nullptr;
    QPushButton *autoBtn_     = nullptr;
    QCheckBox   *showDetect_  = nullptr;
    QLabel      *autoStatus_  = nullptr;
    QLabel      *statusLabel_ = nullptr;
    QLabel      *logStatusLabel_ = nullptr;
    QLabel      *arduinoLabel_   = nullptr;

    QCheckBox   *advancedModeCheck_ = nullptr;

    QWidget     *autoParamsPanel_   = nullptr;
    QWidget     *targetPanel_       = nullptr;

    QTabWidget  *tabs_        = nullptr;
    QWidget     *settingsTab_ = nullptr;

    QPushButton *missionBtn_   = nullptr;
    QLabel      *missionLabel_ = nullptr;
    cv::VideoWriter missionVideo_;
    bool            missionRecording_ = false;
    QString         missionVideoPath_;

    QSpinBox *hueCenterSpin_ = nullptr;
    QSpinBox *hueTolSpin_    = nullptr;
    QSpinBox *minSatSpin_    = nullptr;
    QSpinBox *minValSpin_    = nullptr;
    QSpinBox *minAreaSpin_   = nullptr;
    QPushButton *swatch_     = nullptr;
    QLabel      *maskPreview_ = nullptr;
    QLabel      *pickHint_   = nullptr;

    enum class DetectorMode { Sticker, Object };
    DetectorMode   detectorMode_ = DetectorMode::Sticker;

    QRadioButton   *rbModeSticker_    = nullptr;
    QRadioButton   *rbModeObject_     = nullptr;
    QStackedWidget *targetStack_      = nullptr;

    QPushButton    *loadModelBtn_     = nullptr;
    QPushButton    *unloadModelBtn_   = nullptr;
    QLabel         *modelStatusLabel_ = nullptr;
    QComboBox      *targetClassCombo_ = nullptr;
    QDoubleSpinBox *confThresholdSpin_= nullptr;

    ObjectDetector  objDetector_;
    QString         targetClass_;

    QComboBox *bitrateCombo_    = nullptr;
    QComboBox *resolutionCombo_ = nullptr;

    MapWidget   *mapWidget_      = nullptr;
    QPushButton *mapRequestBtn_  = nullptr;
    QPushButton *slamToggleBtn_  = nullptr;
    QPushButton *clearMapBtn_    = nullptr;
    QPushButton *cancelGoalBtn_  = nullptr;
    QCheckBox   *mapAutoCheck_   = nullptr;
    QTimer      *mapAutoTimer_   = nullptr;
    QByteArray   mapBuffer_;
    QLabel      *mapStatusLabel_ = nullptr;

    QSlider *slDeadbandFar_     = nullptr;
    QSlider *slDeadbandNear_    = nullptr;
    QSlider *slHysteresis_      = nullptr;
    QSlider *slStopArea_        = nullptr;
    QSlider *slMinSafeDist_     = nullptr;
    QSlider *slTurnPulse_       = nullptr;
    QSlider *slEmaAlpha_        = nullptr;
    QLabel  *lbDeadbandFar_     = nullptr;
    QLabel  *lbDeadbandNear_    = nullptr;
    QLabel  *lbHysteresis_      = nullptr;
    QLabel  *lbStopArea_        = nullptr;
    QLabel  *lbMinSafeDist_     = nullptr;
    QLabel  *lbTurnPulse_       = nullptr;
    QLabel  *lbEmaAlpha_        = nullptr;
    bool     autoParamsUpdating_ = false;

    QSlider *slSpeed_  = nullptr;
    QLabel  *lbSpeed_  = nullptr;
    QSlider *slTurnMs_ = nullptr;
    QLabel  *lbTurnMs_ = nullptr;

    QTimer *pingTimer_   = nullptr;
    QTimer *statusTimer_ = nullptr;
    QTimer *videoTimer_  = nullptr;

    std::unique_ptr<TCPClient>     client_;
    std::unique_ptr<VideoReceiver> video_;
    std::unique_ptr<AutoSurvey>    autoSurvey_;
    StickerDetector                detector_;

    bool connected_    = false;
    bool videoStarted_ = false;
    bool telemetryOn_  = false;

    bool   slidersUpdating_ = false;
    int    framesSinceMaskUpdate_ = 0;
    
    bool attemptConnect(bool isReconnect);
    void scheduleReconnect();
    void stopReconnect();

    QTimer* reconnectTimer_       = nullptr;
    qint64  reconnectDeadlineMs_  = 0;
    int     reconnectAttempt_     = 0;
};

#endif
