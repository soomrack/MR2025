#ifndef AUTOSURVEY_H
#define AUTOSURVEY_H

#include <QObject>
#include <QTimer>
#include <functional>
#include <QString>
#include "stickerdetector.h"

class AutoSurvey : public QObject {
    Q_OBJECT
public:
    enum class State {
        Idle = 0, Searching, Aligning, Approaching, Reached, Blocked
    };

    explicit AutoSurvey(QObject* parent = nullptr);

    void start();
    void stop();
    bool isActive() const { return state_ != State::Idle; }
    State state() const { return state_; }
    QString stateText() const;

    void onStickerInfo(const StickerInfo& info);
    void onSensors(int distanceCm, bool blocked);

    using SendFn = std::function<void(const QString&)>;
    void setSendFunction(SendFn fn) { send_ = std::move(fn); }

    float centerDeadbandFar()  const { return centerDeadbandFar_; }
    float centerDeadbandNear() const { return centerDeadbandNear_; }
    float centerHysteresis()   const { return centerHysteresis_; }
    float stopAreaHigh()       const { return stopAreaHigh_; }
    float nearZoneRatio()      const { return nearZoneRatio_; }
    int   minSafeDistCm()      const { return minSafeDistCm_; }
    int   turnPulseMs()        const { return static_cast<int>(turnPulseMs_); }
    int   forwardPulseMs()     const { return static_cast<int>(forwardPulseMs_); }
    float emaAlpha()           const { return emaAlpha_; }

    void setCenterDeadbandFar (float v) { centerDeadbandFar_  = v; }
    void setCenterDeadbandNear(float v) { centerDeadbandNear_ = v; }
    void setCenterHysteresis  (float v) { centerHysteresis_   = v; }
    void setStopAreaHigh      (float v) { stopAreaHigh_       = v; }
    void setNearZoneRatio     (float v) { nearZoneRatio_      = v; }
    void setMinSafeDistCm     (int   v) { minSafeDistCm_      = v; }
    void setTurnPulseMs       (int   v) { turnPulseMs_        = v; }
    void setForwardPulseMs    (int   v) { forwardPulseMs_     = v; }
    void setEmaAlpha          (float v) { emaAlpha_           = v; }

    void resetParamsToDefault();
    float currentDeadband() const;

signals:
    void stateChanged(int state);
    void logMessage(const QString& text);

private slots:
    void tick();

private:
    void transition(State s);
    void sendCmd(const QString& raw);
    void sendMove(const QString& what);
    void debugTick();

    State   state_ = State::Idle;
    SendFn  send_;
    QTimer* tickTimer_ = nullptr;

    float centerDeadbandFar_    = 0.18f;
    float centerDeadbandNear_   = 0.35f;
    float nearZoneRatio_        = 0.04f;
    float centerHysteresis_     = 0.07f;
    float stopAreaHigh_         = 0.20f;
    int   minSafeDistCm_        = 18;
    int   statusPollTicks_      = 5;
    qint64 turnPulseMs_         = 300;
    qint64 forwardPulseMs_      = 400;
    float emaAlpha_             = 0.30f;

    StickerInfo lastSticker_;
    bool        haveFreshFrame_ = false;
    int         lastDistCm_     = -1;
    bool        lastBlocked_    = false;

    bool  haveSmoothed_         = false;
    float smoothErrX_           = 0.0f;
    float smoothAreaRatio_      = 0.0f;

    qint64 lastSeenMs_          = 0;
    int    graceMs_             = 800;

    QString lastTurnDir_;
    qint64  lastTurnSentMs_     = 0;
    qint64  lastForwardSentMs_  = 0;
    QString lastLinearCmd_;
    bool    reachedLatched_     = false;

    int     framesTotal_        = 0;
    qint64  lastDebugMs_        = 0;
    int     tickCounter_        = 0;
    bool    everFoundSticker_   = false;
    qint64  searchStartMs_      = 0;
    int     noStickerWarnings_  = 0;
};

#endif