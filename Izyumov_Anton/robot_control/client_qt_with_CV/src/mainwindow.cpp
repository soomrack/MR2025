#include "mainwindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QFormLayout>
#include <QColorDialog>
#include <QSettings>
#include <QFont>
#include <QMetaObject>
#include <QDateTime>
#include <QScrollArea>
#include <QScreen>
#include <QGuiApplication>
#include <QTabWidget>
#include <QApplication>
#include <QFileDialog>
#include <QFile>
#include <QTextStream>
#include <QThread>
#include <QButtonGroup>
#include <opencv2/imgproc.hpp>
#include <cstdio>
#include <cmath>

namespace {
	constexpr int kReconnectIntervalMs = 10000;   // 10 с
	constexpr int kReconnectTimeoutMs  = 120000;  // 2 мин
}

static QHash<QString, QString> parseKv(const QString& s) {
    QHash<QString, QString> map;
    const QStringList parts = s.split(' ', Qt::SkipEmptyParts);
    for (const QString& p : parts) {
        int eq = p.indexOf('=');
        if (eq > 0) map.insert(p.left(eq), p.mid(eq + 1));
    }
    return map;
}

static QString tsNow() {
    return QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
}

static StickerInfo detectionToSticker(const ObjectDetector::Detection& d) {
    StickerInfo s;
    s.found      = true;
    s.center     = d.center;
    s.area       = static_cast<float>(d.bbox.width * d.bbox.height);
    s.areaRatio  = d.areaRatio;
    s.fillRatio  = 1.0f;
    s.errorX     = d.errorX;
    s.bbox       = d.bbox;
    s.maskPixels = static_cast<int>(s.area);
    return s;
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setupUI();

    client_ = std::make_unique<TCPClient>();
    client_->setMessageCallback([this](const std::string& msg) {
        QString q = QString::fromStdString(msg);
        QMetaObject::invokeMethod(this, [this, q]() {
            handleServerMessage(q);
        }, Qt::QueuedConnection);
    });
    client_->setErrorCallback([this](const std::string& msg) {
        QString q = QString::fromStdString(msg);
        QMetaObject::invokeMethod(this, [this, q]() {
            appendSystem("[ERR] " + q, "#ff5555");
            performDisconnect(false);
        }, Qt::QueuedConnection);
    });

    autoSurvey_ = std::make_unique<AutoSurvey>();
    autoSurvey_->setSendFunction([this](const QString& cmd){
        if (client_ && connected_) client_->send(cmd.toStdString());
    });
    connect(autoSurvey_.get(), &AutoSurvey::stateChanged, this, [this](int){
        if (autoStatus_)
            autoStatus_->setText(QString("[AUTO] %1").arg(autoSurvey_->stateText()));
    });
    connect(autoSurvey_.get(), &AutoSurvey::logMessage, this,
        [this](const QString& text){ appendSystem(text, "#e8c86a"); });

    pingTimer_ = new QTimer(this);
    pingTimer_->setInterval(3000);
    connect(pingTimer_, &QTimer::timeout, this, &MainWindow::onPing);

    statusTimer_ = new QTimer(this);
    statusTimer_->setInterval(5000);
    connect(statusTimer_, &QTimer::timeout, this, [this]{
        if (!connected_ || !client_) return;
        if (autoSurvey_ && autoSurvey_->isActive()) return;
        if (telemetryOn_) client_->send("/status");
    });

    videoTimer_ = new QTimer(this);
    videoTimer_->setInterval(33);
    connect(videoTimer_, &QTimer::timeout, this, &MainWindow::onVideoTick);

    updateSwatch();
    syncAutoParamsFromSurvey();

    setFocusPolicy(Qt::StrongFocus);
}

MainWindow::~MainWindow() { onDisconnect(); }

void MainWindow::keyPressEvent(QKeyEvent* event) {
    if (event->isAutoRepeat()) { event->accept(); return; }

    QWidget* focus = QApplication::focusWidget();
    if (qobject_cast<QLineEdit*>(focus) ||
        qobject_cast<QSpinBox*>(focus)  ||
        qobject_cast<QSlider*>(focus)   ||
        qobject_cast<QTextEdit*>(focus) ||
        qobject_cast<QComboBox*>(focus))
    {
        QMainWindow::keyPressEvent(event);
        return;
    }

    if (!connected_ || !client_) { QMainWindow::keyPressEvent(event); return; }

    switch (event->key()) {
        case Qt::Key_W:     client_->send("/move forward"); event->accept(); return;
        case Qt::Key_S:     client_->send("/move back");    event->accept(); return;
        case Qt::Key_A:     client_->send("/move left");    event->accept(); return;
        case Qt::Key_D:     client_->send("/move right");   event->accept(); return;
        case Qt::Key_Space: client_->send("/move stop");    event->accept(); return;
        case Qt::Key_B:     client_->send("/beep");         event->accept(); return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::setupUI() {
    setWindowTitle("Robot client");

    QScreen* scr = QGuiApplication::primaryScreen();
    if (scr) {
        const QRect avail = scr->availableGeometry();
        int w = std::min(1500, static_cast<int>(avail.width()  * 0.94));
        int h = std::min( 950, static_cast<int>(avail.height() * 0.92));
        w = std::max(w, 1000);
        h = std::max(h, 640);
        resize(w, h);
        move(avail.x() + (avail.width()  - w) / 2,
             avail.y() + (avail.height() - h) / 2);
    } else {
        resize(1280, 800);
    }
    setMinimumSize(1000, 640);

    QWidget *central = new QWidget(this);
    setCentralWidget(central);
    QVBoxLayout *root = new QVBoxLayout(central);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    QVBoxLayout *topPanel = new QVBoxLayout();
    topPanel->setSpacing(4);

    QHBoxLayout *row1 = new QHBoxLayout();
    row1->setSpacing(6);

    row1->addWidget(new QLabel("IP:"));
    ipEdit_ = new QLineEdit("192.168.0.15");
    ipEdit_->setFixedWidth(110);
    row1->addWidget(ipEdit_);

    row1->addWidget(new QLabel("Port:"));
    portSpin_ = new QSpinBox();
    portSpin_->setRange(1, 65535);
    portSpin_->setValue(7000);
    portSpin_->setFixedWidth(80);
    row1->addWidget(portSpin_);

    connectBtn_    = new QPushButton("Connect");
    disconnectBtn_ = new QPushButton("Disconnect");
    disconnectBtn_->setEnabled(false);
    row1->addWidget(connectBtn_);
    row1->addWidget(disconnectBtn_);

    row1->addSpacing(12);

    slamToggleBtn_ = new QPushButton("SLAM: off");
    slamToggleBtn_->setCheckable(true);
    slamToggleBtn_->setEnabled(false);
    slamToggleBtn_->setMinimumWidth(100);
    row1->addWidget(slamToggleBtn_);

    mapRequestBtn_ = new QPushButton("Запрос карты");
    mapRequestBtn_->setEnabled(false);
    row1->addWidget(mapRequestBtn_);

    clearMapBtn_ = new QPushButton("Очистить карту");
    clearMapBtn_->setEnabled(false);
    row1->addWidget(clearMapBtn_);

    cancelGoalBtn_ = new QPushButton("Отмена цели");
    cancelGoalBtn_->setEnabled(false);
    row1->addWidget(cancelGoalBtn_);

    mapAutoCheck_ = new QCheckBox("Авто (0.5 с)");
    mapAutoCheck_->setChecked(true);
    row1->addWidget(mapAutoCheck_);

    row1->addStretch();

    arduinoLabel_ = new QLabel("Arduino: —");
    arduinoLabel_->setStyleSheet("color: gray; font-weight: bold;");
    row1->addWidget(arduinoLabel_);

    statusLabel_ = new QLabel("Disconnected");
    statusLabel_->setStyleSheet("color: red; font-weight: bold;");
    row1->addWidget(statusLabel_);

    QHBoxLayout *row2 = new QHBoxLayout();
    row2->setSpacing(6);

    logBtn_ = new QPushButton("Логировать");
    logBtn_->setCheckable(true);
    logBtn_->setEnabled(false);
    logBtn_->setMinimumWidth(120);
    row2->addWidget(logBtn_);

    collectBtn_ = new QPushButton("Сбор данных");
    collectBtn_->setEnabled(false);
    row2->addWidget(collectBtn_);

    autoBtn_ = new QPushButton("Авто поиск");
    autoBtn_->setCheckable(true);
    autoBtn_->setEnabled(false);
    autoBtn_->setMinimumWidth(120);
    row2->addWidget(autoBtn_);

    missionBtn_ = new QPushButton("Миссия");
    missionBtn_->setCheckable(true);
    missionBtn_->setEnabled(false);
    missionBtn_->setMinimumWidth(100);
    row2->addWidget(missionBtn_);

    missionLabel_ = new QLabel("");
    missionLabel_->setStyleSheet("color: #e8c86a; font-weight: bold;");
    missionLabel_->setMinimumWidth(140);
    row2->addWidget(missionLabel_);

    showDetect_ = new QCheckBox("Показать детекцию");
    showDetect_->setChecked(true);
    row2->addWidget(showDetect_);

    row2->addStretch();

    advancedModeCheck_ = new QCheckBox("Расширенный режим");
    advancedModeCheck_->setChecked(false);
    advancedModeCheck_->setStyleSheet(
        "font-weight: bold; color: #7ec8e3; padding: 0 8px 0 8px;");
    advancedModeCheck_->setToolTip(
        "Показать SLAM, детекцию объектов (DNN) и все связанные настройки");
    row2->addWidget(advancedModeCheck_);

    row2->addSpacing(12);

    autoStatus_ = new QLabel("[AUTO] выкл");
    autoStatus_->setStyleSheet("color: #e8c86a; font-weight: bold;");
    row2->addWidget(autoStatus_);

    logStatusLabel_ = new QLabel("лог: —");
    logStatusLabel_->setStyleSheet("color: gray;");
    row2->addWidget(logStatusLabel_);

    topPanel->addLayout(row1);
    topPanel->addLayout(row2);
    root->addLayout(topPanel);

    tabs_ = new QTabWidget(this);
    QTabWidget *tabs = tabs_;
    tabs->setDocumentMode(true);

    {
        QWidget *tab = new QWidget();
        QVBoxLayout *v = new QVBoxLayout(tab);
        v->setContentsMargins(6, 6, 6, 6);
        v->setSpacing(4);

        QSplitter *split = new QSplitter(Qt::Horizontal, tab);

        videoWidget_ = new VideoWidget(this);
        videoWidget_->setMinimumSize(320, 240);
        videoWidget_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        split->addWidget(videoWidget_);

        mapWidget_ = new MapWidget(this);
        mapWidget_->setMinimumSize(320, 240);
        mapWidget_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        split->addWidget(mapWidget_);

        split->setStretchFactor(0, 1);
        split->setStretchFactor(1, 1);
        split->setSizes({700, 700});

        v->addWidget(split, 1);

        QHBoxLayout *ctrl = new QHBoxLayout();
        ctrl->setSpacing(6);

        btnForward_ = new QPushButton("\u2191");
        btnBack_    = new QPushButton("\u2193");
        btnLeft_    = new QPushButton("\u2190");
        btnRight_   = new QPushButton("\u2192");
        btnStop_    = new QPushButton("\u25A0");
        beepBtn_    = new QPushButton("Beep");

        for (auto b : {btnForward_, btnBack_, btnLeft_, btnRight_, btnStop_}) {
            b->setFixedSize(42, 42);
            b->setFont(QFont("Arial", 16));
            b->setEnabled(false);
        }
        beepBtn_->setFixedSize(72, 42);
        beepBtn_->setEnabled(false);

        ctrl->addWidget(btnForward_);
        ctrl->addWidget(btnLeft_);
        ctrl->addWidget(btnStop_);
        ctrl->addWidget(btnRight_);
        ctrl->addWidget(btnBack_);

        ctrl->addSpacing(10);

        QGridLayout *sliders = new QGridLayout();
        sliders->setHorizontalSpacing(6);
        sliders->setVerticalSpacing(2);

        sliders->addWidget(new QLabel("Скорость:"), 0, 0);
        slSpeed_ = new QSlider(Qt::Horizontal);
        slSpeed_->setRange(140, 255);
        slSpeed_->setValue(160);
        slSpeed_->setFixedWidth(150);
        slSpeed_->setEnabled(false);
        sliders->addWidget(slSpeed_, 0, 1);
        lbSpeed_ = new QLabel("160");
        lbSpeed_->setFixedWidth(32);
        lbSpeed_->setStyleSheet("color: #7ec8e3; font-weight: bold;");
        lbSpeed_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        sliders->addWidget(lbSpeed_, 0, 2);

        sliders->addWidget(new QLabel("Поворот:"), 1, 0);
        slTurnMs_ = new QSlider(Qt::Horizontal);
        slTurnMs_->setRange(50, 2000);
        slTurnMs_->setValue(600);
        slTurnMs_->setFixedWidth(150);
        slTurnMs_->setEnabled(false);
        sliders->addWidget(slTurnMs_, 1, 1);
        lbTurnMs_ = new QLabel("600 мс");
        lbTurnMs_->setFixedWidth(48);
        lbTurnMs_->setStyleSheet("color: #7ec8e3; font-weight: bold;");
        lbTurnMs_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        sliders->addWidget(lbTurnMs_, 1, 2);

        ctrl->addLayout(sliders);

        ctrl->addSpacing(10);
        ctrl->addWidget(beepBtn_);
        ctrl->addStretch();

        v->addLayout(ctrl);

        QHBoxLayout *infoRow = new QHBoxLayout();
        infoRow->setSpacing(6);
        infoRow->addWidget(buildVideoPanel(), 0);
        infoRow->addWidget(buildSensorPanel(), 1);
        v->addLayout(infoRow);

        tabs->addTab(tab, "Рабочая");
    }

    tabs->addTab(buildLogPanel(), "Логи");

    {
        QWidget *tab = new QWidget();
        settingsTab_ = tab;

        QVBoxLayout *v = new QVBoxLayout(tab);
        v->setContentsMargins(6, 6, 6, 6);
        v->setSpacing(8);

        QScrollArea *scroll = new QScrollArea(tab);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setFrameShape(QFrame::NoFrame);

        QWidget *content = new QWidget();
        QVBoxLayout *contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(8);

        autoParamsPanel_ = buildAutoParamsPanel();
        contentLayout->addWidget(autoParamsPanel_);

        targetPanel_ = buildTargetPanel();
        contentLayout->addWidget(targetPanel_);

        contentLayout->addStretch();

        scroll->setWidget(content);
        v->addWidget(scroll);

        tabs->addTab(tab, "Настройки");
    }

    root->addWidget(tabs, 1);

    connect(connectBtn_,    &QPushButton::clicked, this, &MainWindow::onConnect);
    connect(disconnectBtn_, &QPushButton::clicked, this, &MainWindow::onDisconnect);
    connect(logBtn_,        &QPushButton::clicked, this, &MainWindow::onToggleLogging);
    connect(collectBtn_,    &QPushButton::clicked, this, &MainWindow::onManualCollect);
    connect(autoBtn_,       &QPushButton::clicked, this, &MainWindow::onToggleAutoSurvey);
    connect(missionBtn_,    &QPushButton::clicked, this, &MainWindow::onToggleMission);
    connect(videoWidget_,   &VideoWidget::pixelPicked,
            this,           &MainWindow::onPixelPicked);

    connect(btnForward_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/move forward");
    });
    connect(btnBack_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/move back");
    });
    connect(btnLeft_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/move left");
    });
    connect(btnRight_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/move right");
    });
    connect(btnStop_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/move stop");
    });
    connect(beepBtn_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/beep");
    });

    connect(slSpeed_, &QSlider::valueChanged, this, [this](int v){
        lbSpeed_->setText(QString::number(v));
        if (connected_ && client_)
            client_->send(QString("/speed %1").arg(v).toStdString());
    });
    connect(slTurnMs_, &QSlider::valueChanged, this, [this](int v){
        lbTurnMs_->setText(QString::number(v) + " мс");
        if (connected_ && client_)
            client_->send(QString("/turn %1").arg(v).toStdString());
    });

    connect(slamToggleBtn_, &QPushButton::toggled,
            this, &MainWindow::onSlamToggle);
    connect(mapRequestBtn_, &QPushButton::clicked,
            this, &MainWindow::onMapRequest);
    connect(clearMapBtn_, &QPushButton::clicked,
            this, &MainWindow::onMapClear);
    connect(cancelGoalBtn_, &QPushButton::clicked, this, [this]{
        if (client_ && connected_) client_->send("/goal cancel");
    });
    connect(mapWidget_, &MapWidget::goalPicked,
            this, &MainWindow::onMapGoal);

    mapAutoTimer_ = new QTimer(this);
    mapAutoTimer_->setInterval(500);
    connect(mapAutoTimer_, &QTimer::timeout,
            this, &MainWindow::onMapAutoRequest);

    connect(advancedModeCheck_, &QCheckBox::toggled,
            this, &MainWindow::applyAdvancedMode);

    {
        QSettings s("ui.ini", QSettings::IniFormat);
        bool adv = s.value("advancedMode", false).toBool();
        advancedModeCheck_->setChecked(adv);
    }
    applyAdvancedMode(advancedModeCheck_->isChecked());
}

void MainWindow::applyAdvancedMode(bool on) {
    if (slamToggleBtn_)  slamToggleBtn_->setVisible(on);
    if (mapRequestBtn_)  mapRequestBtn_->setVisible(on);
    if (clearMapBtn_)    clearMapBtn_->setVisible(on);
    if (cancelGoalBtn_)  cancelGoalBtn_->setVisible(on);
    if (mapAutoCheck_)   mapAutoCheck_->setVisible(on);
    if (mapWidget_)      mapWidget_->setVisible(on);

    if (autoBtn_)         autoBtn_->setVisible(on);
    if (showDetect_)      showDetect_->setVisible(on);
    if (autoStatus_)      autoStatus_->setVisible(on);
    if (autoParamsPanel_) autoParamsPanel_->setVisible(on);
    if (targetPanel_)     targetPanel_->setVisible(on);

    if (tabs_ && settingsTab_) {
        int idx = tabs_->indexOf(settingsTab_);
        if (on) {
            if (idx < 0) tabs_->addTab(settingsTab_, "Настройки");
        } else {
            if (idx >= 0) tabs_->removeTab(idx);
        }
    }

    if (!on && connected_ && client_) {
        if (slamToggleBtn_ && slamToggleBtn_->isChecked()) {
            client_->send("/slam off");
            slamToggleBtn_->setChecked(false);
            slamToggleBtn_->setText("SLAM: off");
            appendSystem("[UI] SLAM выключен (базовый режим)", "#e8c86a");
        }
        if (autoSurvey_ && autoSurvey_->isActive()) {
            autoSurvey_->stop();
            if (autoBtn_) autoBtn_->setChecked(false);
            appendSystem("[UI] Авто-поиск остановлен (базовый режим)", "#e8c86a");
        }
        if (mapAutoTimer_) mapAutoTimer_->stop();
    } else if (on && connected_ && client_) {
        if (mapAutoTimer_ &&
            mapAutoCheck_ && mapAutoCheck_->isChecked() &&
            slamToggleBtn_ && slamToggleBtn_->isChecked())
        {
            mapAutoTimer_->start();
        }
    }

    QSettings s("ui.ini", QSettings::IniFormat);
    s.setValue("advancedMode", on);

    appendSystem(QString("[UI] Расширенный режим: %1")
                 .arg(on ? "включён" : "выключен"), "#7ec8e3");
}

void MainWindow::startMissionRecording() {
    if (missionRecording_) return;

    missionVideoPath_ = QString("mission_%1.avi")
        .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"));

    cv::Size sz(640, 480);
    int fourcc = cv::VideoWriter::fourcc('M','J','P','G');
    missionVideo_.open(missionVideoPath_.toStdString(),
                       fourcc, 25.0, sz, /*isColor=*/true);

    if (!missionVideo_.isOpened()) {
        appendSystem("[MISSION] Не удалось открыть файл для записи: "
                     + missionVideoPath_, "#ff5555");
        return;
    }

    missionRecording_ = true;
    appendSystem("[MISSION] Запись видео: " + missionVideoPath_, "#55ff88");
}

void MainWindow::stopMissionRecording() {
    if (!missionRecording_) return;
    missionVideo_.release();
    missionRecording_ = false;
    appendSystem("[MISSION] Видео сохранено: " + missionVideoPath_, "#55ff88");
}

void MainWindow::onToggleMission() {
    if (!connected_ || !client_) {
        missionBtn_->setChecked(false);
        return;
    }

    if (missionBtn_->isChecked()) {
        startMissionRecording();
        client_->send("/mission start");
        appendSystem("[MISSION] Запуск", "#7ec8e3");
    } else {
        client_->send("/mission cancel");
        stopMissionRecording();
        appendSystem("[MISSION] Отмена", "#e8c86a");
    }
}

void MainWindow::onMapRequest() {
    if (!connected_ || !client_) return;
    mapBuffer_.clear();
    client_->send("/map request");
    client_->send("/map dist");
    appendSystem("[MAP] запрошена карта (+ dist)", "#7ec8e3");
}

void MainWindow::onMapAutoRequest() {
    if (!mapAutoCheck_ || !mapAutoCheck_->isChecked()) return;
    if (!connected_ || !client_) return;
    if (slamToggleBtn_ && !slamToggleBtn_->isChecked()) return;
    mapBuffer_.clear();
    client_->send("/map request");
    client_->send("/map dist");
}

void MainWindow::onMapClear() {
    if (mapWidget_) mapWidget_->clearMap();
    if (connected_ && client_) client_->send("/map clear");
    appendSystem("[MAP] карта очищена", "#e8c86a");
}

void MainWindow::onSlamToggle(bool on) {
    if (!connected_ || !client_) { slamToggleBtn_->setChecked(false); return; }
    client_->send(on ? "/slam on" : "/slam off");
    slamToggleBtn_->setText(on ? "SLAM: on" : "SLAM: off");

    if (mapAutoTimer_) {
        if (on && mapAutoCheck_ && mapAutoCheck_->isChecked())
            mapAutoTimer_->start();
        else
            mapAutoTimer_->stop();
    }
}

void MainWindow::onMapGoal(int x_mm, int y_mm) {
    if (!connected_ || !client_) return;
    client_->send(QString("/goal %1 %2").arg(x_mm).arg(y_mm).toStdString());
    appendSystem(QString("[MAP] цель %1, %2 мм").arg(x_mm).arg(y_mm), "#7ec8e3");
}

QWidget *MainWindow::buildVideoPanel() {
    QGroupBox *box = new QGroupBox("Видео");
    QHBoxLayout *h = new QHBoxLayout(box);
    h->setContentsMargins(6, 2, 6, 2);
    h->setSpacing(4);

    h->addWidget(new QLabel("Битрейт:"));
    bitrateCombo_ = new QComboBox();
    bitrateCombo_->addItem("300",  300);
    bitrateCombo_->addItem("500",  500);
    bitrateCombo_->addItem("800",  800);
    bitrateCombo_->addItem("1200", 1200);
    bitrateCombo_->addItem("1500", 1500);
    bitrateCombo_->addItem("2000", 2000);
    bitrateCombo_->setCurrentIndex(2);
    bitrateCombo_->setEnabled(false);
    bitrateCombo_->setFixedWidth(70);
    h->addWidget(bitrateCombo_);

    h->addSpacing(8);
    h->addWidget(new QLabel("Разрешение:"));
    resolutionCombo_ = new QComboBox();
    resolutionCombo_->addItem("320x240", "320 240");
    resolutionCombo_->addItem("480x360", "480 360");
    resolutionCombo_->addItem("640x480", "640 480");
    resolutionCombo_->addItem("800x600", "800 600");
    resolutionCombo_->setCurrentIndex(2);
    resolutionCombo_->setEnabled(false);
    resolutionCombo_->setFixedWidth(90);
    h->addWidget(resolutionCombo_);

    h->addStretch();

    connect(bitrateCombo_, QOverload<int>::of(&QComboBox::activated),
            this, &MainWindow::onBitrateChanged);
    connect(resolutionCombo_, QOverload<int>::of(&QComboBox::activated),
            this, &MainWindow::onResolutionChanged);

    return box;
}

void MainWindow::onBitrateChanged() {
    if (!connected_ || !client_) return;
    int kbps = bitrateCombo_->currentData().toInt();
    client_->send(QString("/video bitrate %1").arg(kbps).toStdString());
    appendSystem(QString("[VIDEO] запрошен битрейт %1 kbps").arg(kbps), "#7ec8e3");
}

void MainWindow::onResolutionChanged() {
    if (!connected_ || !client_) return;
    QString res = resolutionCombo_->currentData().toString();
    client_->send(QString("/video resolution %1").arg(res).toStdString());
    appendSystem(QString("[VIDEO] запрошено разрешение %1")
                 .arg(resolutionCombo_->currentText()), "#7ec8e3");
}

QWidget *MainWindow::buildTargetPanel() {
    QGroupBox *box = new QGroupBox("Цель");
    QVBoxLayout *outer = new QVBoxLayout(box);
    outer->setContentsMargins(8, 6, 8, 6);
    outer->setSpacing(6);

    QHBoxLayout *modeRow = new QHBoxLayout();
    modeRow->setSpacing(8);
    modeRow->addWidget(new QLabel("Режим:"));

    rbModeSticker_ = new QRadioButton("Стикер (HSV)");
    rbModeObject_  = new QRadioButton("Объект (DNN)");
    rbModeSticker_->setChecked(true);

    QButtonGroup *bg = new QButtonGroup(this);
    bg->addButton(rbModeSticker_, 0);
    bg->addButton(rbModeObject_,  1);

    modeRow->addWidget(rbModeSticker_);
    modeRow->addWidget(rbModeObject_);
    modeRow->addStretch();
    outer->addLayout(modeRow);

    connect(rbModeSticker_, &QRadioButton::toggled,
            this, &MainWindow::onDetectorModeChanged);
    connect(rbModeObject_,  &QRadioButton::toggled,
            this, &MainWindow::onDetectorModeChanged);

    targetStack_ = new QStackedWidget();
    targetStack_->addWidget(buildObjectDetectorPanel());

    {
        QWidget *hsvPage = new QWidget();
        QVBoxLayout *hsvL = new QVBoxLayout(hsvPage);
        hsvL->setContentsMargins(0, 0, 0, 0);
        hsvL->setSpacing(6);

        QHBoxLayout *row1 = new QHBoxLayout();
        row1->setSpacing(4);
        row1->addWidget(new QLabel("Пресеты:"));

        struct PresetDef { const char* name; const char* css; StickerDetector::Preset p; };
        static const PresetDef defs[] = {
            {"Жёлтый",   "background-color:#d4c400; color:black;", StickerDetector::Preset::Yellow},
            {"Оранж.",   "background-color:#e08000; color:white;", StickerDetector::Preset::Orange},
            {"Красный",  "background-color:#cc2020; color:white;", StickerDetector::Preset::Red},
            {"Зелёный",  "background-color:#20aa20; color:white;", StickerDetector::Preset::Green},
            {"Голубой",  "background-color:#40c8e0; color:black;", StickerDetector::Preset::Cyan},
            {"Синий",    "background-color:#2040cc; color:white;", StickerDetector::Preset::Blue},
            {"Фиолет.",  "background-color:#8020c0; color:white;", StickerDetector::Preset::Purple},
        };
        for (const auto& d : defs) {
            QPushButton *b = new QPushButton(d.name);
            b->setFixedHeight(26);
            b->setStyleSheet(d.css);
            b->setProperty("presetValue", static_cast<int>(d.p));
            connect(b, &QPushButton::clicked, this, &MainWindow::onPresetClicked);
            row1->addWidget(b);
        }
        row1->addStretch();
        hsvL->addLayout(row1);

        QHBoxLayout *row2 = new QHBoxLayout();
        row2->setSpacing(6);

        row2->addWidget(new QLabel("H:"));
        hueCenterSpin_ = new QSpinBox(); hueCenterSpin_->setRange(0,180); hueCenterSpin_->setValue(110); hueCenterSpin_->setFixedWidth(55);
        row2->addWidget(hueCenterSpin_);
        row2->addWidget(new QLabel("±"));
        hueTolSpin_    = new QSpinBox(); hueTolSpin_->setRange(0,90);    hueTolSpin_->setValue(20);  hueTolSpin_->setFixedWidth(50);
        row2->addWidget(hueTolSpin_);

        row2->addSpacing(6);
        row2->addWidget(new QLabel("S≥:"));
        minSatSpin_ = new QSpinBox(); minSatSpin_->setRange(0,255); minSatSpin_->setValue(100); minSatSpin_->setFixedWidth(55);
        row2->addWidget(minSatSpin_);

        row2->addWidget(new QLabel("V≥:"));
        minValSpin_ = new QSpinBox(); minValSpin_->setRange(0,255); minValSpin_->setValue(80); minValSpin_->setFixedWidth(55);
        row2->addWidget(minValSpin_);

        row2->addWidget(new QLabel("Area≥:"));
        minAreaSpin_ = new QSpinBox(); minAreaSpin_->setRange(5,50000); minAreaSpin_->setValue(120); minAreaSpin_->setFixedWidth(80);
        row2->addWidget(minAreaSpin_);

        row2->addStretch();

        swatch_ = new QPushButton();
        swatch_->setFixedSize(26, 26);
        swatch_->setToolTip("Клик — выбрать цвет через QColorDialog");
        row2->addWidget(swatch_);

        QPushButton *saveBtn = new QPushButton("Сохр");
        saveBtn->setFixedHeight(24);
        QPushButton *loadBtn = new QPushButton("Загр");
        loadBtn->setFixedHeight(24);
        QPushButton *resetBtn = new QPushButton("Сброс");
        resetBtn->setFixedHeight(24);
        row2->addWidget(saveBtn);
        row2->addWidget(loadBtn);
        row2->addWidget(resetBtn);

        hsvL->addLayout(row2);

        QHBoxLayout *row3 = new QHBoxLayout();
        row3->setSpacing(10);

        pickHint_ = new QLabel("клик по видео = пипетка (взять цвет с пикселя)");
        pickHint_->setStyleSheet("color: #7ec8e3; font-style: italic;");
        row3->addWidget(pickHint_);
        row3->addStretch();

        row3->addWidget(new QLabel("маска:"));
        maskPreview_ = new QLabel();
        maskPreview_->setFixedSize(160, 120);
        maskPreview_->setStyleSheet(
            "background-color: black; border: 1px solid #444;");
        row3->addWidget(maskPreview_);
        hsvL->addLayout(row3);

        connect(hueCenterSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MainWindow::onHsvSliderChanged);
        connect(hueTolSpin_,    QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MainWindow::onHsvSliderChanged);
        connect(minSatSpin_,    QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MainWindow::onHsvSliderChanged);
        connect(minValSpin_,    QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MainWindow::onHsvSliderChanged);
        connect(minAreaSpin_,   QOverload<int>::of(&QSpinBox::valueChanged),
                this, &MainWindow::onHsvSliderChanged);

        connect(swatch_,   &QPushButton::clicked, this, &MainWindow::onSwatchClicked);
        connect(saveBtn,   &QPushButton::clicked, this, &MainWindow::onSaveTarget);
        connect(loadBtn,   &QPushButton::clicked, this, &MainWindow::onLoadTarget);
        connect(resetBtn,  &QPushButton::clicked, this, &MainWindow::onResetTarget);

        targetStack_->addWidget(hsvPage);
    }

    targetStack_->setCurrentIndex(1);

    outer->addWidget(targetStack_);
    return box;
}

QWidget *MainWindow::buildObjectDetectorPanel() {
    QWidget *page = new QWidget();
    QVBoxLayout *v = new QVBoxLayout(page);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);

    QHBoxLayout *rowStatus = new QHBoxLayout();
    rowStatus->setSpacing(6);
    rowStatus->addWidget(new QLabel("Модель:"));
    modelStatusLabel_ = new QLabel("не загружена");
    modelStatusLabel_->setStyleSheet("color: #ffaa00; font-weight: bold;");
    rowStatus->addWidget(modelStatusLabel_, 1);
    v->addLayout(rowStatus);

    QHBoxLayout *rowBtns = new QHBoxLayout();
    rowBtns->setSpacing(6);
    loadModelBtn_   = new QPushButton("Загрузить модель…");
    unloadModelBtn_ = new QPushButton("Выгрузить");
    loadModelBtn_->setFixedHeight(28);
    unloadModelBtn_->setFixedHeight(28);
    unloadModelBtn_->setEnabled(false);
    rowBtns->addWidget(loadModelBtn_);
    rowBtns->addWidget(unloadModelBtn_);
    rowBtns->addStretch();
    v->addLayout(rowBtns);

    QHBoxLayout *rowParams = new QHBoxLayout();
    rowParams->setSpacing(8);
    rowParams->addWidget(new QLabel("Целевой класс:"));
    targetClassCombo_ = new QComboBox();
    targetClassCombo_->setMinimumWidth(140);
    targetClassCombo_->setEnabled(false);
    rowParams->addWidget(targetClassCombo_, 1);

    rowParams->addWidget(new QLabel("Порог:"));
    confThresholdSpin_ = new QDoubleSpinBox();
    confThresholdSpin_->setRange(0.10, 0.95);
    confThresholdSpin_->setSingleStep(0.05);
    confThresholdSpin_->setValue(0.50);
    confThresholdSpin_->setFixedWidth(70);
    rowParams->addWidget(confThresholdSpin_);
    v->addLayout(rowParams);

    QLabel *hint = new QLabel(
        "Нужны файлы MobileNet-SSD: <b>.prototxt</b> и <b>.caffemodel</b>.");
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #888; font-size: 9pt;");
    v->addWidget(hint);

    connect(loadModelBtn_,   &QPushButton::clicked, this, &MainWindow::onLoadModel);
    connect(unloadModelBtn_, &QPushButton::clicked, this, &MainWindow::onUnloadModel);
    connect(targetClassCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onTargetClassChanged);

    return page;
}

void MainWindow::onDetectorModeChanged() {
    if (!targetStack_) return;
    if (rbModeObject_->isChecked()) {
        detectorMode_ = DetectorMode::Object;
        targetStack_->setCurrentIndex(0);
        appendSystem("[TARGET] Режим: детектор объектов (DNN)");
    } else {
        detectorMode_ = DetectorMode::Sticker;
        targetStack_->setCurrentIndex(1);
        appendSystem("[TARGET] Режим: стикер (HSV)");
    }
}

void MainWindow::onLoadModel() {
    const QString config = QFileDialog::getOpenFileName(
        this, "Выберите .prototxt (config)", QString(),
        "Prototxt (*.prototxt);;Все файлы (*)");
    if (config.isEmpty()) return;

    const QString weights = QFileDialog::getOpenFileName(
        this, "Выберите .caffemodel (weights)", QString(),
        "Caffemodel (*.caffemodel);;Все файлы (*)");
    if (weights.isEmpty()) return;

    const QString classes = QFileDialog::getOpenFileName(
        this, "labels (опционально, Cancel — пропустить)", QString(),
        "Все файлы (*)");

    if (!objDetector_.loadModel(weights, config, classes)) {
        modelStatusLabel_->setText("ошибка загрузки");
        modelStatusLabel_->setStyleSheet("color: #ff5555; font-weight: bold;");
        appendSystem("[DNN] Не удалось загрузить модель", "#ff5555");
        return;
    }

    modelStatusLabel_->setText(
        QString("загружена: %1  (%2 классов)")
            .arg(objDetector_.modelDescription())
            .arg(objDetector_.classes().size()));
    modelStatusLabel_->setStyleSheet("color: #55ff88; font-weight: bold;");
    unloadModelBtn_->setEnabled(true);

    targetClassCombo_->blockSignals(true);
    targetClassCombo_->clear();
    const QStringList cls = objDetector_.classes();
    int preferIdx = 0;
    for (int i = 0; i < cls.size(); ++i) {
        targetClassCombo_->addItem(cls[i]);
        if (cls[i].compare("person", Qt::CaseInsensitive) == 0) preferIdx = i;
    }
    targetClassCombo_->setCurrentIndex(preferIdx);
    targetClassCombo_->setEnabled(true);
    targetClassCombo_->blockSignals(false);
    onTargetClassChanged();

    appendSystem("[DNN] Модель загружена: " + objDetector_.modelDescription(),
                 "#55ff88");
}

void MainWindow::onUnloadModel() {
    objDetector_.unload();
    modelStatusLabel_->setText("не загружена");
    modelStatusLabel_->setStyleSheet("color: #ffaa00; font-weight: bold;");
    unloadModelBtn_->setEnabled(false);

    targetClassCombo_->blockSignals(true);
    targetClassCombo_->clear();
    targetClassCombo_->setEnabled(false);
    targetClassCombo_->blockSignals(false);
    targetClass_.clear();

    appendSystem("[DNN] Модель выгружена");
}

void MainWindow::onTargetClassChanged() {
    if (!targetClassCombo_ || !targetClassCombo_->isEnabled()) {
        targetClass_.clear();
        return;
    }
    targetClass_ = targetClassCombo_->currentText();
    appendSystem("[DNN] Целевой класс: " + targetClass_, "#7ec8e3");
}

QWidget *MainWindow::buildAutoParamsPanel() {
    QGroupBox *box = new QGroupBox("Авто: параметры");
    QGridLayout *g = new QGridLayout(box);
    g->setContentsMargins(8, 6, 8, 6);
    g->setHorizontalSpacing(8);
    g->setVerticalSpacing(4);

    auto mkRow = [&](int row, const QString& name,
                     int lo, int hi, int init,
                     QSlider*& outS, QLabel*& outL) {
        QLabel *nameL = new QLabel(name);
        nameL->setMinimumWidth(150);
        g->addWidget(nameL, row, 0);
        outS = new QSlider(Qt::Horizontal);
        outS->setRange(lo, hi);
        outS->setValue(init);
        outS->setMinimumWidth(100);
        g->addWidget(outS, row, 1);
        outL = new QLabel();
        outL->setFixedWidth(60);
        outL->setStyleSheet("color: #7ec8e3; font-weight: bold;");
        outL->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        g->addWidget(outL, row, 2);
        connect(outS, &QSlider::valueChanged,
                this, &MainWindow::onAutoParamChanged);
    };

    mkRow(0, "Мёртвая зона (далеко)",  5,  50,  18, slDeadbandFar_,  lbDeadbandFar_);
    mkRow(1, "Мёртвая зона (близко)", 10,  80,  35, slDeadbandNear_, lbDeadbandNear_);
    mkRow(2, "Гистерезис",             0,  30,   7, slHysteresis_,   lbHysteresis_);
    mkRow(3, "Порог остановки",       10, 400, 200, slStopArea_,     lbStopArea_);
    mkRow(4, "Аварийный стоп, см",     5, 100,  18, slMinSafeDist_,  lbMinSafeDist_);
    mkRow(5, "Импульс поворота, мс", 100, 800, 300, slTurnPulse_,    lbTurnPulse_);
    mkRow(6, "Сглаживание (EMA×100)",  5,  80,  30, slEmaAlpha_,     lbEmaAlpha_);

    QHBoxLayout *btns = new QHBoxLayout();
    QPushButton *resetBtn = new QPushButton("Сброс");
    QPushButton *saveBtn  = new QPushButton("Сохранить");
    QPushButton *loadBtn  = new QPushButton("Загрузить");
    for (auto b : {resetBtn, saveBtn, loadBtn}) b->setFixedHeight(24);
    btns->addStretch();
    btns->addWidget(resetBtn);
    btns->addWidget(saveBtn);
    btns->addWidget(loadBtn);
    g->addLayout(btns, 7, 0, 1, 3);

    connect(resetBtn, &QPushButton::clicked, this, &MainWindow::onResetAutoParams);
    connect(saveBtn,  &QPushButton::clicked, this, &MainWindow::onSaveAutoParams);
    connect(loadBtn,  &QPushButton::clicked, this, &MainWindow::onLoadAutoParams);
    return box;
}

QWidget *MainWindow::buildSensorPanel() {
    QGroupBox *box = new QGroupBox("Состояние");
    QHBoxLayout *h = new QHBoxLayout(box);
    h->setContentsMargins(6, 2, 6, 2);
    h->setSpacing(10);

    auto mkItem = [&](const QString& name, QLabel*& valOut,
                      const QString& init = "--") {
        QLabel *nameL = new QLabel(name);
        nameL->setStyleSheet("color: #b0b0b0;");
        h->addWidget(nameL);

        QLabel *l = new QLabel(init);
        QFont f = l->font();
        f.setPointSize(f.pointSize() + 1);
        f.setBold(true);
        l->setFont(f);
        l->setStyleSheet("color: #7ec8e3;");
        l->setMinimumWidth(50);
        h->addWidget(l);
        valOut = l;
    };

    mkItem("Темп:",    tempVal_);
    mkItem("Влажн:",   humVal_);
    mkItem("Дист:",    distVal_);
    mkItem("Блок:",    blockVal_);
    mkItem("Движ:",    moveVal_);
    mkItem("Uptime:",  uptimeVal_);

    h->addStretch();
    return box;
}

QWidget *MainWindow::buildLogPanel() {
    QWidget *tab = new QWidget(this);
    QHBoxLayout *h = new QHBoxLayout(tab);
    h->setContentsMargins(8, 8, 8, 8);
    h->setSpacing(8);

    QGroupBox *telemBox = new QGroupBox("Телеметрия (данные с датчиков)");
    QVBoxLayout *tv = new QVBoxLayout(telemBox);
    tv->setContentsMargins(6, 6, 6, 6);
    tv->setSpacing(4);

    telemEdit_ = new QTextEdit(this);
    telemEdit_->setReadOnly(true);
    telemEdit_->setFont(QFont("Monospace", 10));
    telemEdit_->setStyleSheet(
        "background-color: #0f1a1f; color: #d4d4d4; padding: 4px;");
    telemEdit_->document()->setMaximumBlockCount(5000);
    tv->addWidget(telemEdit_);

    QHBoxLayout *telemBtns = new QHBoxLayout();
    QPushButton *saveTelem  = new QPushButton("Сохранить…");
    QPushButton *clearTelem = new QPushButton("Очистить");
    saveTelem->setFixedHeight(26);
    clearTelem->setFixedHeight(26);
    telemBtns->addStretch();
    telemBtns->addWidget(saveTelem);
    telemBtns->addWidget(clearTelem);
    tv->addLayout(telemBtns);

    connect(clearTelem, &QPushButton::clicked, this, [this]{ telemEdit_->clear(); });
    connect(saveTelem,  &QPushButton::clicked, this, [this]{
        const QString defName = QString("telemetry_%1.txt")
            .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"));
        const QString path = QFileDialog::getSaveFileName(
            this, "Сохранить телеметрию", defName,
            "Текстовые файлы (*.txt);;Все файлы (*)");
        if (path.isEmpty()) return;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            appendSystem("[ERR] Не удалось сохранить: " + path, "#ff5555");
            return;
        }
        QTextStream ts(&f);
        ts << telemEdit_->toPlainText();
        f.close();
        appendSystem("[SYS] Телеметрия сохранена: " + path, "#7ec8e3");
    });

    QGroupBox *sysBox = new QGroupBox("Система (служебные сообщения)");
    QVBoxLayout *sv = new QVBoxLayout(sysBox);
    sv->setContentsMargins(6, 6, 6, 6);
    sv->setSpacing(4);

    logEdit_ = new QTextEdit(this);
    logEdit_->setReadOnly(true);
    logEdit_->setFont(QFont("Monospace", 10));
    logEdit_->setStyleSheet(
        "background-color: #1e1e1e; color: #d4d4d4; padding: 4px;");
    logEdit_->document()->setMaximumBlockCount(2000);
    sv->addWidget(logEdit_);

    QHBoxLayout *sysBtns = new QHBoxLayout();
    QPushButton *saveSys  = new QPushButton("Сохранить…");
    QPushButton *clearSys = new QPushButton("Очистить");
    saveSys->setFixedHeight(26);
    clearSys->setFixedHeight(26);
    sysBtns->addStretch();
    sysBtns->addWidget(saveSys);
    sysBtns->addWidget(clearSys);
    sv->addLayout(sysBtns);

    connect(clearSys, &QPushButton::clicked, this, [this]{ logEdit_->clear(); });
    connect(saveSys,  &QPushButton::clicked, this, [this]{
        const QString defName = QString("client_log_%1.txt")
            .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"));
        const QString path = QFileDialog::getSaveFileName(
            this, "Сохранить системный лог", defName,
            "Текстовые файлы (*.txt);;Все файлы (*)");
        if (path.isEmpty()) return;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            appendSystem("[ERR] Не удалось сохранить: " + path, "#ff5555");
            return;
        }
        QTextStream ts(&f);
        ts << logEdit_->toPlainText();
        f.close();
        appendSystem("[SYS] Системный лог сохранён: " + path, "#7ec8e3");
    });

    QSplitter *split = new QSplitter(Qt::Horizontal, tab);
    split->addWidget(telemBox);
    split->addWidget(sysBox);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setSizes({700, 500});
    h->addWidget(split);
    return tab;
}

void MainWindow::syncTargetWidgetsFromDetector() {
    slidersUpdating_ = true;
    hueCenterSpin_->setValue(detector_.hueCenter());
    hueTolSpin_->setValue(detector_.hueTol());
    minSatSpin_->setValue(detector_.minSat());
    minValSpin_->setValue(detector_.minVal());
    minAreaSpin_->setValue(static_cast<int>(detector_.minArea()));
    slidersUpdating_ = false;
    updateSwatch();
}

void MainWindow::updateSwatch() {
    QColor c = detector_.representativeColor();
    swatch_->setStyleSheet(QString(
        "background-color: %1; border: 2px solid #555; border-radius: 3px;")
        .arg(c.name()));
    swatch_->setToolTip(QString("Примерный цвет цели: %1").arg(c.name()));
}

void MainWindow::syncAutoParamsFromSurvey() {
    if (!autoSurvey_) return;
    autoParamsUpdating_ = true;
    slDeadbandFar_->setValue (static_cast<int>(autoSurvey_->centerDeadbandFar()  * 100.0f));
    slDeadbandNear_->setValue(static_cast<int>(autoSurvey_->centerDeadbandNear() * 100.0f));
    slHysteresis_->setValue  (static_cast<int>(autoSurvey_->centerHysteresis()   * 100.0f));
    slStopArea_->setValue    (static_cast<int>(autoSurvey_->stopAreaHigh()       * 1000.0f));
    slMinSafeDist_->setValue (autoSurvey_->minSafeDistCm());
    slTurnPulse_->setValue   (autoSurvey_->turnPulseMs());
    slEmaAlpha_->setValue    (static_cast<int>(autoSurvey_->emaAlpha()           * 100.0f));
    autoParamsUpdating_ = false;
    onAutoParamChanged();
}

void MainWindow::onPixelPicked(const QPoint& imagePos, const QColor& color) {
    if (slidersUpdating_) return;
    detector_.pickFromColor(color);
    syncTargetWidgetsFromDetector();
    int hQt = color.hue(); if (hQt < 0) hQt = 0;
    appendSystem(QString("[PICK] pixel=(%1,%2) RGB=(%3,%4,%5) "
                         "HSV_Qt=(%6,%7,%8) → H_cv=%9")
                 .arg(imagePos.x()).arg(imagePos.y())
                 .arg(color.red()).arg(color.green()).arg(color.blue())
                 .arg(hQt).arg(color.saturation()).arg(color.value())
                 .arg(detector_.hueCenter()),
                 "#7ec8e3");
}

void MainWindow::onHsvSliderChanged() {
    if (slidersUpdating_) return;
    detector_.setHsv(hueCenterSpin_->value(),
                     hueTolSpin_->value(),
                     minSatSpin_->value(),
                     minValSpin_->value());
    detector_.setMinArea(static_cast<float>(minAreaSpin_->value()));
    updateSwatch();
}

void MainWindow::onResetTarget() {
    detector_.resetToDefault();
    syncTargetWidgetsFromDetector();
    appendSystem("[TARGET] Сброс к дефолтному голубому");
}

void MainWindow::onPresetClicked() {
    QPushButton *b = qobject_cast<QPushButton*>(sender());
    if (!b) return;
    const int pv = b->property("presetValue").toInt();
    detector_.setPreset(static_cast<StickerDetector::Preset>(pv));
    syncTargetWidgetsFromDetector();
    appendSystem(QString("[TARGET] Пресет: %1 (H=%2±%3 S≥%4 V≥%5)")
                 .arg(b->text())
                 .arg(detector_.hueCenter()).arg(detector_.hueTol())
                 .arg(detector_.minSat()).arg(detector_.minVal()),
                 "#7ec8e3");
}

void MainWindow::onSwatchClicked() {
    QColor initial = detector_.representativeColor();
    QColor chosen = QColorDialog::getColor(initial, this,
                        "Цвет целевого маркера",
                        QColorDialog::DontUseNativeDialog);
    if (!chosen.isValid()) return;
    detector_.pickFromColor(chosen);
    syncTargetWidgetsFromDetector();
    appendSystem(QString("[TARGET] Выбран цвет %1 → H_cv=%2 S≥%3 V≥%4")
                 .arg(chosen.name())
                 .arg(detector_.hueCenter())
                 .arg(detector_.minSat())
                 .arg(detector_.minVal()),
                 "#7ec8e3");
}

void MainWindow::onSaveTarget() {
    QSettings s("target.ini", QSettings::IniFormat);
    s.setValue("hueCenter", detector_.hueCenter());
    s.setValue("hueTol",    detector_.hueTol());
    s.setValue("minSat",    detector_.minSat());
    s.setValue("minVal",    detector_.minVal());
    s.setValue("minArea",   detector_.minArea());
    appendSystem("[TARGET] Сохранено в target.ini", "#7ec8e3");
}

void MainWindow::onLoadTarget() {
    QSettings s("target.ini", QSettings::IniFormat);
    if (!s.contains("hueCenter")) {
        appendSystem("[TARGET] target.ini не найден или пустой", "#ffaa00");
        return;
    }
    detector_.setHsv(s.value("hueCenter", 110).toInt(),
                     s.value("hueTol",    20 ).toInt(),
                     s.value("minSat",    100).toInt(),
                     s.value("minVal",    80 ).toInt());
    detector_.setMinArea(s.value("minArea", 120.0).toFloat());
    syncTargetWidgetsFromDetector();
    appendSystem("[TARGET] Загружено из target.ini", "#7ec8e3");
}

void MainWindow::onAutoParamChanged() {
    lbDeadbandFar_->setText (QString::number(slDeadbandFar_->value()  / 100.0, 'f', 2));
    lbDeadbandNear_->setText(QString::number(slDeadbandNear_->value() / 100.0, 'f', 2));
    lbHysteresis_->setText  (QString::number(slHysteresis_->value()   / 100.0, 'f', 2));
    lbStopArea_->setText    (QString::number(slStopArea_->value()     / 1000.0,'f', 3));
    lbMinSafeDist_->setText (QString::number(slMinSafeDist_->value()) + " см");
    lbTurnPulse_->setText   (QString::number(slTurnPulse_->value())   + " мс");
    lbEmaAlpha_->setText    (QString::number(slEmaAlpha_->value()     / 100.0, 'f', 2));

    if (autoParamsUpdating_) return;
    if (!autoSurvey_) return;

    autoSurvey_->setCenterDeadbandFar (slDeadbandFar_->value()  / 100.0f);
    autoSurvey_->setCenterDeadbandNear(slDeadbandNear_->value() / 100.0f);
    autoSurvey_->setCenterHysteresis  (slHysteresis_->value()   / 100.0f);
    autoSurvey_->setStopAreaHigh      (slStopArea_->value()     / 1000.0f);
    autoSurvey_->setMinSafeDistCm     (slMinSafeDist_->value());
    autoSurvey_->setTurnPulseMs       (slTurnPulse_->value());
    autoSurvey_->setEmaAlpha          (slEmaAlpha_->value()     / 100.0f);
}

void MainWindow::onResetAutoParams() {
    if (!autoSurvey_) return;
    autoSurvey_->resetParamsToDefault();
    syncAutoParamsFromSurvey();
}

void MainWindow::onSaveAutoParams() {
    if (!autoSurvey_) return;
    QSettings s("autosurvey.ini", QSettings::IniFormat);
    s.setValue("centerDeadbandFar",  autoSurvey_->centerDeadbandFar());
    s.setValue("centerDeadbandNear", autoSurvey_->centerDeadbandNear());
    s.setValue("centerHysteresis",   autoSurvey_->centerHysteresis());
    s.setValue("stopAreaHigh",       autoSurvey_->stopAreaHigh());
    s.setValue("minSafeDistCm",      autoSurvey_->minSafeDistCm());
    s.setValue("turnPulseMs",        autoSurvey_->turnPulseMs());
    s.setValue("emaAlpha",           autoSurvey_->emaAlpha());
    appendSystem("[AUTO] параметры сохранены в autosurvey.ini", "#7ec8e3");
}

void MainWindow::onLoadAutoParams() {
    if (!autoSurvey_) return;
    QSettings s("autosurvey.ini", QSettings::IniFormat);
    if (!s.contains("centerDeadbandFar")) {
        appendSystem("[AUTO] autosurvey.ini не найден", "#ffaa00");
        return;
    }
    autoSurvey_->setCenterDeadbandFar (s.value("centerDeadbandFar",  0.18f).toFloat());
    autoSurvey_->setCenterDeadbandNear(s.value("centerDeadbandNear", 0.35f).toFloat());
    autoSurvey_->setCenterHysteresis  (s.value("centerHysteresis",   0.07f).toFloat());
    autoSurvey_->setStopAreaHigh      (s.value("stopAreaHigh",       0.20f).toFloat());
    autoSurvey_->setMinSafeDistCm     (s.value("minSafeDistCm",      18   ).toInt());
    autoSurvey_->setTurnPulseMs       (s.value("turnPulseMs",        300  ).toInt());
    autoSurvey_->setEmaAlpha          (s.value("emaAlpha",           0.30f).toFloat());
    syncAutoParamsFromSurvey();
    appendSystem("[AUTO] параметры загружены из autosurvey.ini", "#7ec8e3");
}

void MainWindow::appendSystem(const QString& text, const QString& color) {
    QString line = "[" + tsNow() + "] " + text;
    if (color.isEmpty()) logEdit_->append(line);
    else logEdit_->append("<font color='" + color + "'>" + line + "</font>");
}

void MainWindow::appendTelemetry(const QString& text, const QString& color) {
    QString line = "[" + tsNow() + "] " + text;
    if (color.isEmpty()) telemEdit_->append(line);
    else telemEdit_->append("<font color='" + color + "'>" + line + "</font>");
}

void MainWindow::updateSensorsFromPayload(const QString& payload) {
    auto kv = parseKv(payload);

    if (kv.contains("t")) tempVal_->setText(kv["t"] + " \u00B0C");
    if (kv.contains("h")) humVal_->setText(kv["h"] + " %");
    if (kv.contains("d")) distVal_->setText(kv["d"] + " см");

    if (kv.contains("b")) {
        bool b = (kv["b"] == "1");
        blockVal_->setText(b ? "ДА" : "нет");
        blockVal_->setStyleSheet(b ? "color: #ff5555; font-weight: bold;"
                                   : "color: #55ff88; font-weight: bold;");
    }
    if (kv.contains("m")) moveVal_->setText(kv["m"]);

    if (kv.contains("up")) {
        qint64 ms  = kv["up"].toLongLong();
        qint64 sec = ms / 1000;
        int hh = static_cast<int>(sec / 3600);
        int mm = static_cast<int>((sec % 3600) / 60);
        int ss = static_cast<int>(sec % 60);
        uptimeVal_->setText(QString("%1:%2:%3")
            .arg(hh, 2, 10, QChar('0')).arg(mm, 2, 10, QChar('0'))
            .arg(ss, 2, 10, QChar('0')));
    }

    if (autoSurvey_ && autoSurvey_->isActive()) {
        int  cm = kv.value("d", "-1").toInt();
        bool bl = kv.value("b", "0") == "1";
        autoSurvey_->onSensors(cm, bl);
    }
}

void MainWindow::processFrame(const QImage& frame) {
    if (frame.isNull()) return;

    if (missionRecording_ && missionVideo_.isOpened()) {
        QImage rgb = frame;
        if (rgb.format() != QImage::Format_RGB888)
            rgb = rgb.convertToFormat(QImage::Format_RGB888);
        cv::Mat mat(rgb.height(), rgb.width(), CV_8UC3,
                    const_cast<uchar*>(rgb.constBits()),
                    rgb.bytesPerLine());
        cv::Mat bgr;
        cv::cvtColor(mat, bgr, cv::COLOR_RGB2BGR);

        if (bgr.size() != cv::Size(640, 480)) {
            cv::Mat resized;
            cv::resize(bgr, resized, cv::Size(640, 480));
            missionVideo_.write(resized);
        } else {
            missionVideo_.write(bgr);
        }
    }

    StickerInfo info;
    const bool wantOverlay = showDetect_ && showDetect_->isChecked();

    if (detectorMode_ == DetectorMode::Object && objDetector_.isLoaded()) {
        const float conf = static_cast<float>(confThresholdSpin_->value());
        auto dets = objDetector_.detect(frame, conf);

        bool found = false;
        ObjectDetector::Detection best;
        for (const auto& d : dets) {
            if (d.className.compare(targetClass_, Qt::CaseInsensitive) != 0)
                continue;
            if (!found || d.confidence > best.confidence) {
                best = d;
                found = true;
            }
        }
        if (found) info = detectionToSticker(best);

        if (autoSurvey_ && autoSurvey_->isActive()) {
            autoSurvey_->onStickerInfo(info);
        }

        if (wantOverlay) {
            QImage annotated = frame.copy();
            ObjectDetector::drawOverlay(annotated, dets, targetClass_);
            float db = 0.15f;
            if (autoSurvey_) db = autoSurvey_->currentDeadband();
            QString status;
            if (info.found) {
                status = QString("object %1  conf=%2  errX=%3  ratio=%4")
                    .arg(targetClass_)
                    .arg(best.confidence, 0, 'f', 2)
                    .arg(info.errorX,     0, 'f', 2)
                    .arg(info.areaRatio,  0, 'f', 3);
            } else {
                status = QString("object %1  | НЕ НАЙДЕН (conf=%2)")
                    .arg(targetClass_)
                    .arg(conf, 0, 'f', 2);
            }
            ObjectDetector::drawGuides(annotated, db, status);
            videoWidget_->setFrame(annotated);
        } else {
            videoWidget_->setFrame(frame);
        }
        return;
    }

    info = detector_.detect(frame);

    if (autoSurvey_ && autoSurvey_->isActive()) {
        autoSurvey_->onStickerInfo(info);
    }

    if (wantOverlay) {
        QImage annotated = frame.copy();
        float db = 0.15f;
        if (autoSurvey_) db = autoSurvey_->currentDeadband();
        StickerDetector::drawDebugOverlay(annotated, info, db,
            detector_.hueCenter(), detector_.hueTol(),
            detector_.minSat(), detector_.minVal(), detector_.minArea());
        videoWidget_->setFrame(annotated);
    } else {
        videoWidget_->setFrame(frame);
    }

    if (++framesSinceMaskUpdate_ >= 5) {
        framesSinceMaskUpdate_ = 0;
        QImage maskImg = detector_.lastMaskImage();
        if (!maskImg.isNull() && maskPreview_) {
            maskPreview_->setPixmap(QPixmap::fromImage(maskImg).scaled(
                maskPreview_->size(), Qt::KeepAspectRatio,
                Qt::FastTransformation));
        }
    }
}

void MainWindow::onVideoTick() {
    if (!video_ || !video_->isRunning()) return;

    QImage frame;
    if (!video_->fetchLatestFrame(frame)) return;
    if (frame.isNull()) return;

    processFrame(frame);
}

void MainWindow::handleServerMessage(const QString& msg) {
    static const QString kArd = "arduino: ";
    if (msg.startsWith(kArd)) {
        QString payload = msg.mid(kArd.size());

        if (arduinoLabel_) {
            if (payload == "connected") {
                arduinoLabel_->setText("Arduino: ✓");
                arduinoLabel_->setStyleSheet("color: #55ff88; font-weight: bold;");
            } else if (payload == "disconnected" ||
                       payload == "open failed"   ||
                       payload == "not opened") {
                arduinoLabel_->setText("Arduino: ✗");
                arduinoLabel_->setStyleSheet("color: #ff5555; font-weight: bold;");
            } else if (payload == "write failed") {
                arduinoLabel_->setText("Arduino: ⚠ write");
                arduinoLabel_->setStyleSheet("color: #ffaa00; font-weight: bold;");
            }
        }

        if (payload.startsWith("DATA ") || payload.startsWith("STATE ")) {
            updateSensorsFromPayload(payload);
            appendTelemetry(payload, "#7ec8e3");
            return;
        }
        if (payload.startsWith("EVT auto")) {
            if (payload.startsWith("EVT auto done")) {
                if (missionLabel_) missionLabel_->setText("[MISSION] готово");
                if (missionBtn_)   missionBtn_->setChecked(false);
                stopMissionRecording();
            } else if (payload.startsWith("EVT auto turn_stuck")) {
                if (missionLabel_) missionLabel_->setText("[MISSION] поворот пропущен");
            } else if (payload.startsWith("EVT auto retry_turn")) {
                if (missionLabel_) missionLabel_->setText("[MISSION] повтор поворота");
            } else if (payload.startsWith("EVT auto stuck_turn")) {
                if (missionLabel_) missionLabel_->setText("[MISSION] застрял!");
                if (missionBtn_)   missionBtn_->setChecked(false);
                stopMissionRecording();
            } else {
                const QString step = parseKv(payload).value("step");
                if (missionLabel_) {
                    if      (step == "forward")     missionLabel_->setText("[MISSION] вперёд");
                    else if (step == "turn_around") missionLabel_->setText("[MISSION] разворот");
                    else if (step == "return")      missionLabel_->setText("[MISSION] возврат");
                    else if (step == "turn_back")   missionLabel_->setText("[MISSION] разворот");
                    else if (step == "aborted")     missionLabel_->setText("[MISSION] отменено");
                }
            }
            appendTelemetry(payload, "#e8c86a");
            return;
        }
        if (payload.startsWith("EVT ")) { appendTelemetry(payload, "#ffaa00"); return; }
        if (payload.startsWith("ERR ")) { appendTelemetry(payload, "#ff5555"); return; }
        if (payload.startsWith("# "))   { appendTelemetry(payload, "#888888"); return; }

        if (payload == "connected")    { appendSystem("[Arduino] connected", "#55ff88"); return; }
        if (payload == "disconnected" || payload == "open failed")
                                       { appendSystem("[Arduino] " + payload, "#ff5555"); return; }
        if (payload == "write failed") { appendSystem("[Arduino] write failed", "#ff5555"); return; }
        if (payload == "not opened")   { appendSystem("[Arduino] not opened", "#ffaa00"); return; }

        appendSystem("[Arduino] " + payload);
        return;
    }

    if (msg == "mission: started") {
        if (missionLabel_) missionLabel_->setText("[MISSION] вперёд");
        appendSystem("[MISSION] Сервер принял миссию", "#55ff88");
        return;
    }
    if (msg == "mission: at_wall") {
        if (missionLabel_) missionLabel_->setText("[MISSION] сбор данных");
        return;
    }
    if (msg == "mission: turning_back") {
        if (missionLabel_) missionLabel_->setText("[MISSION] разворот");
        return;
    }
    if (msg == "mission: returning") {
        if (missionLabel_) missionLabel_->setText("[MISSION] возврат");
        return;
    }
    if (msg == "mission: complete") {
        if (missionLabel_) missionLabel_->setText("[MISSION] готово");
        appendSystem("[MISSION] Завершено", "#55ff88");
        if (missionBtn_) missionBtn_->setChecked(false);
        stopMissionRecording();
        return;
    }
    if (msg == "mission: cancelled" || msg == "mission: turn_timeout") {
        if (missionLabel_) missionLabel_->setText("[MISSION] отменено");
        appendSystem("[MISSION] " + msg, "#ffaa00");
        if (missionBtn_) missionBtn_->setChecked(false);
        stopMissionRecording();
        return;
    }
    if (msg == "mission: busy" || msg == "mission: error arduino") {
        appendSystem("[MISSION] " + msg, "#ff5555");
        if (missionBtn_) missionBtn_->setChecked(false);
        stopMissionRecording();
        return;
    }

    if (msg.startsWith("map: meta ")) {
        int W, H, res, ox, oy;
        if (sscanf(msg.toStdString().c_str() + 10, "%d %d %d %d %d",
                   &W, &H, &res, &ox, &oy) == 5) {
            mapWidget_->setMapMeta(W, H, res, ox, oy);
            mapBuffer_.clear();
            if (mapStatusLabel_) {
                mapStatusLabel_->setText(QString("Карта: %1×%2, %3 мм/кл")
                                         .arg(W).arg(H).arg(res));
                mapStatusLabel_->setStyleSheet("color: #7ec8e3;");
            }
        }
        return;
    }
    if (msg.startsWith("map: occ bin ")) {
        QByteArray raw = QByteArray::fromBase64(msg.mid(13).toLatin1());
        mapWidget_->appendOccChunk(raw);
        return;
    }
    if (msg.startsWith("map: dist bin ")) {
        QByteArray raw = QByteArray::fromBase64(msg.mid(14).toLatin1());
        mapWidget_->appendDistChunk(raw);
        return;
    }
    if (msg == "map: end") {
        mapWidget_->commitMap();
        return;
    }
    if (msg == "map: cleared") {
        appendSystem("[MAP] карта очищена на сервере", "#e8c86a");
        return;
    }
    if (msg == "map: none") {
        appendSystem("[MAP] сервер без SLAM", "#ffaa00");
        if (mapStatusLabel_) {
            mapStatusLabel_->setText("Карта: сервер без SLAM");
            mapStatusLabel_->setStyleSheet("color: #ffaa00;");
        }
        return;
    }
    if (msg.startsWith("map: saved ")) {
        appendSystem("[MAP] " + msg, "#55ff88");
        return;
    }
    if (msg.startsWith("pose: ")) {
        int x, y, yaw;
        char src[16] = {0};
        if (sscanf(msg.toStdString().c_str() + 6, "%d %d %d %15s",
                   &x, &y, &yaw, src) >= 3) {
            mapWidget_->setPose(x, y, yaw);
        }
        return;
    }
    if (msg.startsWith("path: bin ")) {
        QByteArray raw = QByteArray::fromBase64(msg.mid(10).toLatin1());
        std::vector<std::pair<int,int>> pts;
        pts.reserve(raw.size() / 4);
        for (int i = 0; i + 4 <= raw.size(); i += 4) {
            int16_t x = (int16_t)((uint8_t)raw[i] |
                                  ((uint8_t)raw[i+1] << 8));
            int16_t y = (int16_t)((uint8_t)raw[i+2] |
                                  ((uint8_t)raw[i+3] << 8));
            pts.push_back({ x, y });
        }
        mapWidget_->setPath(pts);
        appendSystem(QString("[MAP] путь: %1 точек").arg(pts.size()), "#7ec8e3");
        return;
    }
    if (msg == "path: clear") {
        mapWidget_->setPath({});
        return;
    }
    if (msg == "goal: reached")     { appendSystem("[MAP] цель достигнута", "#55ff88"); return; }
    if (msg == "goal: unreachable") { appendSystem("[MAP] цель недостижима", "#ffaa00"); return; }
    if (msg == "goal: cancelled")   { appendSystem("[MAP] цель отменена", "#7ec8e3"); return; }
    if (msg == "goal: accepted")    { appendSystem("[MAP] цель принята", "#55ff88"); return; }
    if (msg.startsWith("slam: "))   { appendSystem("[MAP] " + msg, "#7ec8e3"); return; }

    static const QString kTel = "telemetry: ";
    if (msg.startsWith(kTel)) {
        QString body = msg.mid(kTel.size());
        if (body.startsWith("auto ON")) {
            telemetryOn_ = true;
            logBtn_->setChecked(true);
            logBtn_->setText("Логирование ВКЛ");
            logBtn_->setStyleSheet(
                "background-color: #2e7d32; color: white; font-weight: bold;");
            appendSystem("[TELEM] auto-poll ON", "#55ff88");
        } else if (body.startsWith("auto OFF")) {
            telemetryOn_ = false;
            logBtn_->setChecked(false);
            logBtn_->setText("Логировать");
            logBtn_->setStyleSheet("");
            appendSystem("[TELEM] auto-poll OFF");
        } else if (body.startsWith("log ")) {
            QString path = body.mid(4);
            if (logStatusLabel_) {
                logStatusLabel_->setText("лог: " + path);
                logStatusLabel_->setStyleSheet("color: #888;");
            }
            appendSystem("[TELEM] log: " + path);
        } else {
            appendSystem("[TELEM] " + body);
        }
        return;
    }

    if (msg.startsWith("video: bitrate ")) {
        appendSystem("[VIDEO] " + msg, "#7ec8e3");
        return;
    }
    if (msg.startsWith("video: resolution ")) {
        appendSystem("[VIDEO] " + msg, "#7ec8e3");
        return;
    }
    if (msg == "video started" || msg == "video stopped") {
        appendSystem("[VIDEO] " + msg);
        return;
    }
    appendSystem("[RX] " + msg);
}

void MainWindow::onConnect() {
    if (connected_) return;
    stopReconnect();
    attemptConnect(false);
}

bool MainWindow::attemptConnect(bool isReconnect) {
    if (connected_) return true;

    const QString ip = ipEdit_->text();
    const int port   = portSpin_->value();

    if (isReconnect) {
        ++reconnectAttempt_;
        appendSystem(QString("[RECONNECT] попытка %1 → %2:%3")
                     .arg(reconnectAttempt_).arg(ip).arg(port), "#e8c86a");
    } else {
        appendSystem("[SYS] Connecting to " + ip + ":" + QString::number(port));
    }

    if (!client_) {
        return false;
    }

    if (!client_->connectTo(ip.toStdString(), port)) {
        appendSystem("[ERR] connect failed", "#ff5555");
        if (!isReconnect) {
            scheduleReconnect();
        }
        return false;
    }

    connected_ = true;
    stopReconnect();

    connectBtn_->setEnabled(false);
    disconnectBtn_->setEnabled(true);
    for (auto b : {btnForward_, btnBack_, btnLeft_, btnRight_, btnStop_, beepBtn_})
        b->setEnabled(true);
    logBtn_->setEnabled(true);
    collectBtn_->setEnabled(true);
    autoBtn_->setEnabled(true);
    missionBtn_->setEnabled(true);
    slSpeed_->setEnabled(true);
    slTurnMs_->setEnabled(true);
    if (bitrateCombo_)    bitrateCombo_->setEnabled(true);
    if (resolutionCombo_) resolutionCombo_->setEnabled(true);
    if (slamToggleBtn_)   slamToggleBtn_->setEnabled(true);
    if (mapRequestBtn_)   mapRequestBtn_->setEnabled(true);
    if (clearMapBtn_)     clearMapBtn_->setEnabled(true);
    if (cancelGoalBtn_)   cancelGoalBtn_->setEnabled(true);

    if (mapAutoTimer_ && advancedModeCheck_ && advancedModeCheck_->isChecked()
        && slamToggleBtn_ && slamToggleBtn_->isChecked())
    {
        mapAutoTimer_->start();
    }

    if (arduinoLabel_) {
        arduinoLabel_->setText("Arduino: —");
        arduinoLabel_->setStyleSheet("color: gray; font-weight: bold;");
    }

    statusLabel_->setText("Connected");
    statusLabel_->setStyleSheet("color: green; font-weight: bold;");

    video_ = std::make_unique<VideoReceiver>(7001);
    if (video_->start()) {
        videoStarted_ = true;
        if (videoTimer_) videoTimer_->start();
        appendSystem("[VIDEO] UDP receiver started on 7001");
    } else {
        appendSystem("[ERR] video start failed", "#ff5555");
        video_.reset();
    }

    QTimer::singleShot(300, this, [this]() {
        if (connected_) client_->send("/video start");
    });
    QTimer::singleShot(500, this, [this]() {
        if (connected_) client_->send("/arduino connect");
    });
    QTimer::singleShot(2500, this, [this]() {
        if (connected_ && client_) {
            client_->send(QString("/speed %1").arg(slSpeed_->value()).toStdString());
            client_->send(QString("/turn %1").arg(slTurnMs_->value()).toStdString());
            appendSystem("[SYS] Настройки скорости и поворота отправлены");
        }
    });

    pingTimer_->start();
    statusTimer_->start();
    return true;
}

void MainWindow::scheduleReconnect() {
    if (!reconnectTimer_) {
        reconnectTimer_ = new QTimer(this);
        reconnectTimer_->setSingleShot(false);
        connect(reconnectTimer_, &QTimer::timeout,
                this, &MainWindow::onReconnectTick);
    }

    reconnectDeadlineMs_ = QDateTime::currentMSecsSinceEpoch()
                           + kReconnectTimeoutMs;
    reconnectAttempt_ = 0;

    appendSystem(QString("[RECONNECT] Авто-переподключение: интервал %1 с, лимит %2 мин")
                 .arg(kReconnectIntervalMs / 1000)
                 .arg(kReconnectTimeoutMs / 60000), "#e8c86a");

    reconnectTimer_->start(kReconnectIntervalMs);
}

void MainWindow::stopReconnect() {
    if (reconnectTimer_ && reconnectTimer_->isActive())
        reconnectTimer_->stop();
    reconnectDeadlineMs_ = 0;
    reconnectAttempt_    = 0;
}

void MainWindow::onReconnectTick() {
    if (connected_) {
        stopReconnect();
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (reconnectDeadlineMs_ > 0 && now >= reconnectDeadlineMs_) {
        appendSystem(QString("[RECONNECT] Лимит %1 мин исчерпан — попытки прекращены")
                     .arg(kReconnectTimeoutMs / 60000), "#ffaa00");
        stopReconnect();
        return;
    }

    if (attemptConnect(true)) {
        appendSystem("[RECONNECT] Соединение восстановлено", "#55ff88");
    }
}

void MainWindow::onDisconnect() {
    stopReconnect();
    performDisconnect(true);
}

void MainWindow::performDisconnect(bool graceful) {
    if (autoSurvey_ && autoSurvey_->isActive()) {
        autoSurvey_->stop();
        if (autoBtn_) autoBtn_->setChecked(false);
    }
    pingTimer_->stop();
    statusTimer_->stop();
    if (mapAutoTimer_) mapAutoTimer_->stop();

    if (client_) {
        if (client_->isConnected()) {
            if (graceful) {
                client_->send("/goodbye");
                QThread::msleep(50);
            }
            client_->send("/video stop");
        }
        client_->disconnect();
    }

    if (videoTimer_) videoTimer_->stop();
    if (video_) { video_->stop(); video_.reset(); }
    videoStarted_ = false;

    if (!connected_) return;
    connected_ = false;
    telemetryOn_ = false;

    stopMissionRecording();
    if (missionBtn_) {
        missionBtn_->setEnabled(false);
        missionBtn_->setChecked(false);
    }
    if (missionLabel_) missionLabel_->setText("");

    connectBtn_->setEnabled(true);
    disconnectBtn_->setEnabled(false);
    for (auto b : {btnForward_, btnBack_, btnLeft_, btnRight_, btnStop_, beepBtn_})
        b->setEnabled(false);
    logBtn_->setEnabled(false);
    logBtn_->setChecked(false);
    logBtn_->setText("Логировать");
    logBtn_->setStyleSheet("");
    collectBtn_->setEnabled(false);
    autoBtn_->setEnabled(false);
    autoBtn_->setChecked(false);
    autoStatus_->setText("[AUTO] выкл");
    if (slSpeed_)  slSpeed_->setEnabled(false);
    if (slTurnMs_) slTurnMs_->setEnabled(false);
    if (bitrateCombo_)    bitrateCombo_->setEnabled(false);
    if (resolutionCombo_) resolutionCombo_->setEnabled(false);
    if (slamToggleBtn_)   { slamToggleBtn_->setEnabled(false); slamToggleBtn_->setChecked(false); slamToggleBtn_->setText("SLAM: off"); }
    if (mapRequestBtn_)   mapRequestBtn_->setEnabled(false);
    if (clearMapBtn_)     clearMapBtn_->setEnabled(false);
    if (cancelGoalBtn_)   cancelGoalBtn_->setEnabled(false);
    if (logStatusLabel_) {
        logStatusLabel_->setText("лог: —");
        logStatusLabel_->setStyleSheet("color: gray;");
    }
    if (mapStatusLabel_) {
        mapStatusLabel_->setText("Карта: не получена");
        mapStatusLabel_->setStyleSheet("color: gray;");
    }
    if (mapWidget_) mapWidget_->clearMap();

    if (arduinoLabel_) {
        arduinoLabel_->setText("Arduino: —");
        arduinoLabel_->setStyleSheet("color: gray; font-weight: bold;");
    }

    if (tempVal_)   tempVal_->setText("--");
    if (humVal_)    humVal_->setText("--");
    if (distVal_)   distVal_->setText("--");
    if (blockVal_)  { blockVal_->setText("--"); blockVal_->setStyleSheet("color: #7ec8e3;"); }
    if (moveVal_)   moveVal_->setText("--");
    if (uptimeVal_) uptimeVal_->setText("--");

    statusLabel_->setText("Disconnected");
    statusLabel_->setStyleSheet("color: red; font-weight: bold;");
    appendSystem("[SYS] Disconnected");

    if (!graceful) {
        scheduleReconnect();
    }
}

void MainWindow::onPing() { if (connected_) client_->send("/ping"); }

void MainWindow::onToggleLogging() {
    if (!connected_) { logBtn_->setChecked(false); return; }
    if (logBtn_->isChecked()) {
        client_->send("/telemetry on");
        appendSystem("[SYS] Авто-логирование включено (1 Гц)");
    } else {
        client_->send("/telemetry off");
        appendSystem("[SYS] Авто-логирование выключено");
    }
}

void MainWindow::onManualCollect() {
    if (!connected_) return;
    client_->send("/telemetry request");
    appendSystem("[SYS] Запрошен разовый сбор данных");
}

void MainWindow::onToggleAutoSurvey() {
    if (!connected_) { autoBtn_->setChecked(false); return; }

    if (autoBtn_->isChecked()) {
        for (auto b : {btnForward_, btnBack_, btnLeft_, btnRight_, btnStop_})
            b->setEnabled(false);
        autoSurvey_->start();
        autoBtn_->setText("Стоп авто");
        autoBtn_->setStyleSheet(
            "background-color: #b00; color: white; font-weight: bold;");
        if (showDetect_ && !showDetect_->isChecked())
            showDetect_->setChecked(true);
    } else {
        autoSurvey_->stop();
        for (auto b : {btnForward_, btnBack_, btnLeft_, btnRight_, btnStop_})
            b->setEnabled(true);
        autoBtn_->setText("Авто поиск");
        autoBtn_->setStyleSheet("");
    }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
}
