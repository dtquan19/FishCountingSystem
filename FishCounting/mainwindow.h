#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QtCore>
#include <QtGui>
#include <QtWidgets>
#include <QtMultimedia>
#include <QtMultimediaWidgets>
#include <QtNetwork>
#include <QJsonDocument>
#include <QJsonObject>

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();
    
public slots:
    void on_pushButton_StartPause_clicked();
private slots:
    void onUdpReadyRead();
    // video/frame slots
    void onVideoFrameChanged(const QVideoFrame &frame);
    void onSocketReadyRead();
    void onSocketConnected();
    void onSocketDisconnected();
    void on_pushButton_File_clicked();
    void on_pushButton_Pause_clicked();
private:
    Ui::MainWindow *ui;
    int m_sum = 0;
    int m_num = 0;
    bool m_running = false;
    QUdpSocket *m_udp = nullptr;
    // integrated video + network members
    QMediaPlayer *m_player = nullptr;
    QVideoSink *m_sink = nullptr;
    QTcpSocket *m_socket = nullptr;
    QByteArray m_recvBuffer;
    QString m_videoPath;
    bool m_sendEnabled = false;
    int m_frameId = 0;
};
#endif // MAINWINDOW_H
