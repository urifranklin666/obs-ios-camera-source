#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString device READ device NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool live READ live NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)

public:
    explicit Backend(QString receiver);
    QString device() const { return m_device; }
    QString error() const { return m_error; }
    bool running() const { return m_running; }
    bool live() const { return m_live; }
    bool busy() const { return m_busy; }
    bool ready() const { return m_ready; }
    Q_INVOKABLE void toggle();

signals:
    void changed();

private:
    void refresh();
    void updateDevice();
    QString m_receiver, m_device, m_error;
    bool m_running = false;
    bool m_live = false;
    bool m_busy = false;
    bool m_ready = false;
    QProcess m_query, m_action;
    QTimer m_timer;
};
