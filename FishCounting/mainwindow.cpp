#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QMediaPlayer>
#include <QVideoSink>
#include <QTcpSocket>
#include <QBuffer>
#include <QDataStream>
#include <QLabel>
#include <QImage>
#include <QPixmap>
#include <QJsonDocument>
#include <QJsonObject>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // FishCounting main UI — no camera preview in this app. UI initialized.

    // UDP listener to receive per-frame counts from model (JSON messages)
    m_udp = new QUdpSocket(this);
    // bind to IPv4 any address on port 6001 to receive model broadcasts from main.py
    // using AnyIPv4 avoids potential IPv6/::1 vs 127.0.0.1 mismatches on some systems
    bool ok = m_udp->bind(QHostAddress::AnyIPv4, 6001, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    if (!ok) {
        qWarning() << "Failed to bind UDP port 6001 for UI updates:" << m_udp->errorString();
    } else {
        qDebug() << "Listening for UDP on 127.0.0.1:6001";
        connect(m_udp, &QUdpSocket::readyRead, this, &MainWindow::onUdpReadyRead);
    }

    // prepare media player + sink for frame interception
    m_player = new QMediaPlayer(this);
    m_sink = new QVideoSink(this);
    connect(m_sink, &QVideoSink::videoFrameChanged, this, &MainWindow::onVideoFrameChanged);
    m_player->setVideoOutput(m_sink);

    // socket to send frames and receive replies (TCP)
    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::readyRead, this, &MainWindow::onSocketReadyRead);
    connect(m_socket, &QTcpSocket::connected, this, &MainWindow::onSocketConnected);
    connect(m_socket, &QTcpSocket::disconnected, this, &MainWindow::onSocketDisconnected);
}

MainWindow::~MainWindow()
{
    delete ui;
}

// Camera control removed from FishCounting app (handled by CameraViewFish)

void MainWindow::on_pushButton_StartPause_clicked()
{
    if (!m_running) {
        // start counting
        m_running = true;
        ui->pushButton_StartPause->setText(tr("Dừng"));
        // reset num each session
        m_num = 0;
        ui->label_Num->setText(QString::number(m_num));
        // start playback/preview and enable sending frames from this app
        m_sendEnabled = true;
        // require the user to have selected a video file beforehand
        if (m_videoPath.isEmpty()) {
            QMessageBox::warning(this, tr("Chưa chọn file"), tr("Vui lòng chọn file video trước khi bắt đầu."));
            m_running = false;
            ui->pushButton_StartPause->setText(tr("Bắt Đầu Đếm"));
            return;
        }
        // connect socket to server if not connected
        if (m_socket->state() != QAbstractSocket::ConnectedState) {
            m_socket->connectToHost(QHostAddress::LocalHost, 5001);
        }
        // restart sending from beginning of video/session
        m_frameId = 0;
        m_player->setSource(QUrl::fromLocalFile(m_videoPath));
        m_player->setPosition(0);
        m_player->play();
        // disable video source controls while running
        if (ui->groupBox_VideoSource) ui->groupBox_VideoSource->setEnabled(false);
        statusBar()->showMessage(tr("Counting started"), 2000);
        // real implementation: start sending frames to model and update m_num from replies
    } else {
        // pause: add m_num to m_sum
        m_running = false;
        ui->pushButton_StartPause->setText(tr("Bắt Đầu Đếm"));
        m_sum += m_num;
        ui->label_Sum->setText(tr("SUM: %1").arg(m_sum));
        // pause playback/stop sending frames but keep socket connected
        m_sendEnabled = false;
        if (m_player->playbackState() == QMediaPlayer::PlayingState) {
            m_player->stop();
        }
        // do not disconnect socket here; keep connection open for quick resume
        // re-enable video source controls after pausing
        if (ui->groupBox_VideoSource) ui->groupBox_VideoSource->setEnabled(true);
        statusBar()->showMessage(tr("Counting paused; added to Sum"), 2000);
    }
}
void MainWindow::onUdpReadyRead()
{
    while (m_udp && m_udp->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize((int)m_udp->pendingDatagramSize());
        QHostAddress sender;
        quint16 senderPort;
        m_udp->readDatagram(datagram.data(), datagram.size(), &sender, &senderPort);
        if (datagram.isEmpty()) continue;
        qDebug() << "Received UDP datagram:" << QString::fromUtf8(datagram);
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(datagram, &err);
        if (err.error != QJsonParseError::NoError) {
            qWarning() << "Failed to parse UDP JSON:" << err.errorString() << datagram;
            continue;
        }
        QJsonObject obj = doc.object();
        if (obj.contains("num")) {
            int num = obj.value("num").toInt();
            m_num = num;
            // Update big number label (show number only)
            ui->label_Num->setText(QString::number(m_num));
            // keep Sum in sync (sum so far + current frame count)
            ui->label_Sum->setText(QString("SUM: %1").arg(m_sum + m_num));
        }
        if (obj.contains("total")) {
            int total = obj.value("total").toInt();
            // prefer authoritative total if model provides it, but keep our sum consistent
            m_sum = total - m_num;
            ui->label_Sum->setText(QString("SUM: %1").arg(m_sum + m_num));
        }
    }
}

void MainWindow::onVideoFrameChanged(const QVideoFrame &frame)
{
    QVideoFrame vf(frame);
    QImage img = vf.toImage();
    if (img.isNull()) return;

    // forward frame to the UI video widget (if available)
    if (ui->widget_Camera_View) {
        // some QVideoWidget implementations expose videoSink()
        // forward the frame so the UI shows it
        auto sink = ui->widget_Camera_View->videoSink();
        if (sink) sink->setVideoFrame(frame);
    }

    if (!m_sendEnabled) return;

    // encode JPEG
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "JPEG", 80);

    if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
        QByteArray packet;
        QDataStream ds(&packet, QIODevice::WriteOnly);
        ds.setByteOrder(QDataStream::BigEndian);
        quint32 len = (quint32)bytes.size();
        ds << len;
        packet.append(bytes);
        m_socket->write(packet);
        m_socket->flush();
        m_frameId++;
    }
}

void MainWindow::on_pushButton_File_clicked()
{
    QString file = QFileDialog::getOpenFileName(this, tr("Open Video"), QString(), tr("Video Files (*.mp4 *.avi *.mkv);;All Files (*)"));
    if (file.isEmpty()) return;
    m_videoPath = file;
    if (ui->lineEdit_VideoPath) ui->lineEdit_VideoPath->setText(m_videoPath);
}

void MainWindow::onSocketConnected()
{
    qDebug() << "Connected to model server";
}

void MainWindow::onSocketDisconnected()
{
    qDebug() << "Disconnected from model server";
}

void MainWindow::onSocketReadyRead()
{
    if (!m_socket) return;
    m_recvBuffer.append(m_socket->readAll());
    while (true) {
        int nl = m_recvBuffer.indexOf('\n');
        if (nl == -1) break;
        QByteArray line = m_recvBuffer.left(nl);
        m_recvBuffer.remove(0, nl + 1);
        if (line.trimmed().isEmpty()) continue;
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError) {
            qDebug() << "Failed to parse JSON reply:" << err.errorString() << line;
            continue;
        }
        QJsonObject obj = doc.object();
        if (obj.contains("num")) {
            m_num = obj.value("num").toInt();
            ui->label_Num->setText(QString::number(m_num));
            ui->label_Sum->setText(QString("SUM: %1").arg(m_sum + m_num));
        }
        if (obj.contains("total")) {
            int total = obj.value("total").toInt();
            m_sum = total - m_num;
            ui->label_Sum->setText(QString("SUM: %1").arg(m_sum + m_num));
        }
    }
}

void MainWindow::on_pushButton_Pause_clicked()
{
    if (m_running) {
        // perform same pause actions as in toggle
        m_running = false;
        ui->pushButton_StartPause->setText(tr("Bắt Đầu Đếm"));
        m_sum += m_num;
        ui->label_Sum->setText(tr("SUM: %1").arg(m_sum));
        // stop sending frames but keep socket connected for quick resume
        m_sendEnabled = false;
        if (m_player->playbackState() == QMediaPlayer::PlayingState) {
            m_player->stop();
        }
        statusBar()->showMessage(tr("Counting paused; added to Sum"), 2000);

        // show completion dialog similar to UI_2
        QMessageBox doneMsg(this);
        doneMsg.setWindowTitle(tr("Đã Hoàn Thành!"));
        doneMsg.setIcon(QMessageBox::Information);
        QString text = tr("Tổng Số Lượng Đã Đếm:\n%1").arg(m_sum);
        doneMsg.setText(text);
        doneMsg.addButton(tr("Đóng"), QMessageBox::AcceptRole);
        doneMsg.exec();

        // reset num after closing
        m_num = 0;
        ui->label_Num->setText(QString::number(m_num));
    }
}
