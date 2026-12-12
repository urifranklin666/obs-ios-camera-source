#include "backend.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
constexpr auto unit = "hijakk.service";
}

Backend::Backend(QString receiver) : m_receiver(std::move(receiver))
{
    connect(&m_query, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        const auto state = m_query.readAllStandardOutput().trimmed();
        m_running = state == "active" || state == "activating";
        m_ready = !state.isEmpty();
        if (state.isEmpty() && code != 0)
            m_error = QString::fromLocal8Bit(m_query.readAllStandardError()).trimmed();
        updateDevice();
        emit changed();
    });
    connect(&m_query, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_error = m_query.errorString();
            emit changed();
        }
    });
    connect(&m_action, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (code != 0 || status != QProcess::NormalExit)
            m_error = QString::fromLocal8Bit(m_action.readAllStandardError()).trimmed();
        m_busy = false;
        refresh();
        emit changed();
    });
    connect(&m_action, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_error = m_action.errorString();
            m_busy = false;
            emit changed();
        }
    });
    connect(&m_timer, &QTimer::timeout, this, &Backend::refresh);
    m_timer.start(1000);
    refresh();
}

void Backend::updateDevice()
{
    m_device.clear();
    m_live = false;
    const QDir devices("/sys/devices/virtual/video4linux");
    for (const auto &entry : devices.entryList({"video*"}, QDir::Dirs)) {
        QFile name(devices.filePath(entry + "/name"));
        if (!name.open(QIODevice::ReadOnly) || name.readAll().trimmed() != "HiJakk")
            continue;

        m_device = "/dev/" + entry;
        // The exclusive-capabilities device only reports capture once a writer is connected.
        const int fd = open(QFile::encodeName(m_device).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            v4l2_capability caps{};
            if (ioctl(fd, VIDIOC_QUERYCAP, &caps) == 0) {
                const auto flags = (caps.capabilities & V4L2_CAP_DEVICE_CAPS)
                    ? caps.device_caps : caps.capabilities;
                m_live = flags & V4L2_CAP_VIDEO_CAPTURE;
            }
            close(fd);
        }
        return;
    }
}

void Backend::refresh()
{
    if (!m_busy && m_query.state() == QProcess::NotRunning)
        m_query.start("systemctl", {"--user", "show", "--property=ActiveState", "--value", unit});
}

void Backend::toggle()
{
    if (m_busy || !m_ready)
        return;

    m_error.clear();
    if (m_running) {
        m_busy = true;
        m_action.start("systemctl", {"--user", "stop", unit});
    } else if (m_device.isEmpty()) {
        m_error = tr("The HiJakk webcam is missing. Run the setup commands in the README.");
    } else if (!QFileInfo(m_device).isWritable()) {
        m_error = tr("You do not have permission to write to %1.").arg(m_device);
    } else if (!QFileInfo(m_receiver).isExecutable() || QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        m_error = tr("The HiJakk receiver or FFmpeg is missing.");
    } else {
        m_busy = true;
        m_action.start("systemd-run", {"--user", "--unit=hijakk", "--collect", m_receiver});
    }
    emit changed();
}
