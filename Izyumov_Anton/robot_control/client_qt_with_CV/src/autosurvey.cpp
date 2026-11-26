#include "autosurvey.h"
#include <QDateTime>
#include <cmath>

AutoSurvey::AutoSurvey(QObject* parent) : QObject(parent) {
    tickTimer_ = new QTimer(this);
    tickTimer_->setInterval(100);
    connect(tickTimer_, &QTimer::timeout, this, &AutoSurvey::tick);
}

QString AutoSurvey::stateText() const {
    switch (state_) {
        case State::Idle:        return "выкл";
        case State::Searching:   return "поиск";
        case State::Aligning:    return "центрирование";
        case State::Approaching: return "движение";
        case State::Reached:     return reachedLatched_ ? "захват" : "достигнут";
        case State::Blocked:     return "препятствие";
    }
    return "?";
}

void AutoSurvey::start() {
    if (isActive()) return;

    lastSticker_       = {};
    haveFreshFrame_    = false;
    lastDistCm_        = -1;
    lastBlocked_       = false;
    lastTurnDir_.clear();
    lastTurnSentMs_    = 0;
    lastForwardSentMs_ = 0;
    lastLinearCmd_.clear();

    haveSmoothed_       = false;
    smoothErrX_         = 0.0f;
    smoothAreaRatio_    = 0.0f;
    reachedLatched_     = false;

    lastSeenMs_         = 0;

    framesTotal_        = 0;
    lastDebugMs_        = 0;
    tickCounter_        = 0;
    everFoundSticker_   = false;
    searchStartMs_      = 0;
    noStickerWarnings_  = 0;

    transition(State::Searching);
    tickTimer_->start();
    emit logMessage("[AUTO] запуск");
}

void AutoSurvey::stop() {
    if (!isActive()) return;
    tickTimer_->stop();
    sendMove("stop");
    lastLinearCmd_ = "stop";
    reachedLatched_ = false;
    transition(State::Idle);
    emit logMessage("[AUTO] остановлен");
}

void AutoSurvey::onStickerInfo(const StickerInfo& info) {
    if (!isActive()) return;

    lastSticker_    = info;
    haveFreshFrame_ = true;
    framesTotal_++;

    if (info.found) {
        lastSeenMs_ = QDateTime::currentMSecsSinceEpoch();

        if (!haveSmoothed_) {
            smoothErrX_      = info.errorX;
            smoothAreaRatio_ = info.areaRatio;
            haveSmoothed_    = true;
        } else {
            smoothErrX_      = smoothErrX_      * (1.0f - emaAlpha_) + info.errorX    * emaAlpha_;
            smoothAreaRatio_ = smoothAreaRatio_ * (1.0f - emaAlpha_) + info.areaRatio * emaAlpha_;
        }

        if (!everFoundSticker_) {
            everFoundSticker_ = true;
            emit logMessage(QString("[AUTO-DBG] цель найдена: area=%1 ratio=%2 errX=%3")
                            .arg(info.area, 0, 'f', 0)
                            .arg(info.areaRatio, 0, 'f', 3)
                            .arg(info.errorX, 0, 'f', 2));
        }
        searchStartMs_     = 0;
        noStickerWarnings_ = 0;
    }
}

void AutoSurvey::onSensors(int distanceCm, bool blocked) {
    lastDistCm_  = distanceCm;
    lastBlocked_ = blocked;
}

void AutoSurvey::transition(State s) {
    if (state_ == s) return;
    state_ = s;
    emit stateChanged(static_cast<int>(s));
    emit logMessage(QString("[AUTO] %1").arg(stateText()));
}

void AutoSurvey::sendCmd(const QString& raw)   { if (send_) send_(raw); }
void AutoSurvey::sendMove(const QString& what) { sendCmd("/move " + what); }

void AutoSurvey::debugTick() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastDebugMs_ == 0) { lastDebugMs_ = now; return; }
    if (now - lastDebugMs_ < 1000) return;
    lastDebugMs_ = now;

    const qint64 sinceSeen = (lastSeenMs_ > 0) ? (now - lastSeenMs_) : -1;

    QString msg;
    if (!haveFreshFrame_)
        msg = QString("[AUTO-DBG] кадров нет (frames=%1)").arg(framesTotal_);
    else if (lastSticker_.found)
        msg = QString("[AUTO-DBG] ratio=%1 errX=%2 → smooth: %3 / %4")
                .arg(lastSticker_.areaRatio, 0, 'f', 3)
                .arg(lastSticker_.errorX,    0, 'f', 2)
                .arg(smoothAreaRatio_,       0, 'f', 3)
                .arg(smoothErrX_,            0, 'f', 2);
    else
        msg = QString("[AUTO-DBG] цель не найдена (frames=%1, sinceSeen=%2 мс)")
                .arg(framesTotal_)
                .arg(sinceSeen < 0 ? QStringLiteral("—") : QString::number(sinceSeen));
    emit logMessage(msg);
}

void AutoSurvey::tick() {
    if (!isActive()) return;
    ++tickCounter_;

    debugTick();

    if (tickCounter_ % statusPollTicks_ == 0) {
        sendCmd("/status");
    }

    if (reachedLatched_) {
        if (lastLinearCmd_ != "stop") {
            sendMove("stop");
            lastLinearCmd_ = "stop";
        }
        transition(State::Reached);
        return;
    }

    if (lastBlocked_) {
        if (lastLinearCmd_ != "stop") {
            sendMove("stop");
            lastLinearCmd_ = "stop";
        }
        transition(State::Blocked);
        return;
    }
    if (state_ == State::Blocked) {
        transition(State::Searching);
        return;
    }

    if (lastDistCm_ > 0 && lastDistCm_ < minSafeDistCm_) {
        if (lastLinearCmd_ != "stop") {
            sendMove("stop");
            lastLinearCmd_ = "stop";
        }
        reachedLatched_ = true;
        emit logMessage(QString("[AUTO] захват: дистанция %1 см")
                        .arg(lastDistCm_));
        transition(State::Reached);
        return;
    }

    if (!haveFreshFrame_) {
        if (lastLinearCmd_ != "stop") {
            sendMove("stop");
            lastLinearCmd_ = "stop";
        }
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool recentlySeen = lastSticker_.found ||
        (lastSeenMs_ > 0 && (now - lastSeenMs_) <= graceMs_);

    if (!recentlySeen) {
        if (searchStartMs_ == 0) searchStartMs_ = now;

        if (now - searchStartMs_ > 3000 && noStickerWarnings_ < 3) {
            noStickerWarnings_++;
            emit logMessage(QString("[AUTO] цель не видна %1 сек — кручусь в поиске.")
                            .arg((now - searchStartMs_) / 1000));
        }

        const bool due = (now - lastTurnSentMs_ >= turnPulseMs_);
        if (lastLinearCmd_ != "left" || due) {
            sendMove("left");
            lastTurnSentMs_ = now;
            lastLinearCmd_  = "left";
            lastTurnDir_    = "left";
        }
        transition(State::Searching);
        return;
    }

    if (smoothAreaRatio_ >= stopAreaHigh_) {
        if (lastLinearCmd_ != "stop") {
            sendMove("stop");
            lastLinearCmd_ = "stop";
        }
        reachedLatched_ = true;
        emit logMessage(QString("[AUTO] захват: areaRatio=%1 (порог %2)")
                        .arg(smoothAreaRatio_, 0, 'f', 3)
                        .arg(stopAreaHigh_,    0, 'f', 3));
        transition(State::Reached);
        return;
    }

    const float deadband = currentDeadband();
    const float err = smoothErrX_;

    if (std::fabs(err) <= deadband) {
        const bool due = (now - lastForwardSentMs_ >= forwardPulseMs_);
        if (lastLinearCmd_ != "forward" || due) {
            sendMove("forward");
            lastForwardSentMs_ = now;
            lastLinearCmd_     = "forward";
        }
        lastTurnDir_.clear();
        transition(State::Approaching);
        return;
    }

    const QString dir = (err > 0.0f) ? QStringLiteral("right")
                                     : QStringLiteral("left");
    const bool sameDir = (dir == lastTurnDir_);
    const bool due     = (now - lastTurnSentMs_ >= turnPulseMs_);

    if (!sameDir || due) {
        sendMove(dir);
        lastTurnSentMs_ = now;
        lastTurnDir_    = dir;
        lastLinearCmd_  = dir;
    }
    transition(State::Aligning);
}

float AutoSurvey::currentDeadband() const {
    float db = (smoothAreaRatio_ >= nearZoneRatio_)
               ? centerDeadbandNear_
               : centerDeadbandFar_;
    if (state_ == State::Approaching) {
        db += centerHysteresis_;
    }
    return db;
}

void AutoSurvey::resetParamsToDefault() {
    centerDeadbandFar_    = 0.18f;
    centerDeadbandNear_   = 0.35f;
    nearZoneRatio_        = 0.04f;
    centerHysteresis_     = 0.07f;
    stopAreaHigh_         = 0.20f;
    minSafeDistCm_        = 18;
    turnPulseMs_          = 300;
    forwardPulseMs_       = 400;
    emaAlpha_             = 0.30f;
    emit logMessage("[AUTO] параметры сброшены к дефолту");
}