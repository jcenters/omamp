#include "gamepadcontroller.h"

#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>

#ifdef __linux__
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {

#ifdef __linux__
bool testBit(const uint8_t *bits, size_t bit) {
    return (bits[bit / 8] & (1u << (bit % 8))) != 0;
}
#endif

} // namespace

GamepadController::GamepadController(QObject *parent)
    : QObject(parent) {
    m_ltRange = {0, 255};
    m_rtRange = {0, 255};

    m_scanTimer.setInterval(2000);
    connect(&m_scanTimer, &QTimer::timeout, this, &GamepadController::scanForGamepad);
    m_scanTimer.start();

    // Perform an initial non-blocking scan right away.
    scanForGamepad();
}

GamepadController::~GamepadController() {
    closeDevice();
}

double GamepadController::leftX() const {
    return (std::abs(m_dpadX) > 0.01) ? m_dpadX : m_stickLX;
}

double GamepadController::leftY() const {
    return (std::abs(m_dpadY) > 0.01) ? m_dpadY : m_stickLY;
}

double GamepadController::normalizeAxis(int32_t value, int32_t minVal, int32_t maxVal, double deadzone) {
    if (maxVal <= minVal)
        return 0.0;
    const double center = 0.5 * (static_cast<double>(minVal) + static_cast<double>(maxVal));
    const double half = 0.5 * (static_cast<double>(maxVal) - static_cast<double>(minVal));
    if (half <= 0.0)
        return 0.0;
    const double norm = std::clamp((static_cast<double>(value) - center) / half, -1.0, 1.0);
    if (std::abs(norm) < deadzone)
        return 0.0;
    const double scaled = (std::abs(norm) - deadzone) / (1.0 - deadzone);
    return norm < 0.0 ? -scaled : scaled;
}

void GamepadController::injectTestEvent(uint16_t type, uint16_t code, int32_t value) {
    handleEvent(type, code, value);
}

bool GamepadController::isGamepadDevice(int fd) const {
#ifdef __linux__
    std::array<uint8_t, (EV_MAX + 7) / 8 + 1> evBits{};
    if (ioctl(fd, EVIOCGBIT(0, evBits.size()), evBits.data()) < 0)
        return false;
    if (!testBit(evBits.data(), EV_KEY) || !testBit(evBits.data(), EV_ABS))
        return false;

    std::array<uint8_t, (KEY_MAX + 7) / 8 + 1> keyBits{};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, keyBits.size()), keyBits.data()) < 0)
        return false;
    const bool hasGamepadBtn = testBit(keyBits.data(), BTN_GAMEPAD)
                               || testBit(keyBits.data(), BTN_SOUTH)
                               || testBit(keyBits.data(), BTN_JOYSTICK)
                               || testBit(keyBits.data(), BTN_TRIGGER);
    if (!hasGamepadBtn)
        return false;

    std::array<uint8_t, (ABS_MAX + 7) / 8 + 1> absBits{};
    if (ioctl(fd, EVIOCGBIT(EV_ABS, absBits.size()), absBits.data()) < 0)
        return false;
    return testBit(absBits.data(), ABS_X) && testBit(absBits.data(), ABS_Y);
#else
    Q_UNUSED(fd);
    return false;
#endif
}

void GamepadController::scanForGamepad() {
#ifdef __linux__
    if (m_fd >= 0) {
        // Verify the open device still exists.
        if (!QFileInfo::exists(m_devicePath))
            closeDevice();
        return;
    }

    QDir dir(QStringLiteral("/dev/input"));
    if (!dir.exists())
        return;

    const QStringList entries = dir.entryList({QStringLiteral("event*")}, QDir::System | QDir::Readable, QDir::Name);
    for (const QString &entry : entries) {
        const QString fullPath = dir.filePath(entry);
        const QByteArray pathBytes = fullPath.toLocal8Bit();
        const int fd = ::open(pathBytes.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        if (!isGamepadDevice(fd)) {
            ::close(fd);
            continue;
        }

        char nameBuf[128] = {};
        if (ioctl(fd, EVIOCGNAME(sizeof(nameBuf) - 1), nameBuf) >= 0)
            m_deviceName = QString::fromUtf8(nameBuf).trimmed();
        else
            m_deviceName = QStringLiteral("Gamepad");

        auto queryRange = [fd](int axis, AxisRange &out) {
            struct input_absinfo info{};
            if (ioctl(fd, EVIOCGABS(axis), &info) >= 0 && info.maximum > info.minimum) {
                out.min = info.minimum;
                out.max = info.maximum;
            }
        };
        queryRange(ABS_X, m_lxRange);
        queryRange(ABS_Y, m_lyRange);
        queryRange(ABS_RX, m_rxRange);
        queryRange(ABS_RY, m_ryRange);
        queryRange(ABS_Z, m_ltRange);
        queryRange(ABS_RZ, m_rtRange);

        m_fd = fd;
        m_devicePath = fullPath;
        m_notifier = std::make_unique<QSocketNotifier>(m_fd, QSocketNotifier::Read, this);
        connect(m_notifier.get(), &QSocketNotifier::activated, this, &GamepadController::readEvents);
        emit connectedChanged();
        return;
    }
#endif
}

void GamepadController::closeDevice() {
#ifdef __linux__
    const bool wasConnected = m_fd >= 0;
    m_notifier.reset();
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_devicePath.clear();
    m_deviceName.clear();
    m_stickLX = m_stickLY = m_dpadX = m_dpadY = m_rightX = m_rightY = 0.0;
    m_buttonA = m_buttonB = m_buttonC = m_ltPressed = m_rtPressed = false;
    if (wasConnected) {
        emit axesChanged();
        emit buttonsChanged();
        emit connectedChanged();
    }
#endif
}

void GamepadController::readEvents() {
#ifdef __linux__
    if (m_fd < 0)
        return;
    struct input_event ev{};
    for (;;) {
        const ssize_t n = ::read(m_fd, &ev, sizeof(ev));
        if (n == static_cast<ssize_t>(sizeof(ev))) {
            handleEvent(ev.type, ev.code, ev.value);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        // Device disconnected or unreadable.
        closeDevice();
        break;
    }
#endif
}

void GamepadController::handleEvent(uint16_t type, uint16_t code, int32_t value) {
#ifdef __linux__
    if (type == EV_ABS) {
        bool axesDirty = false;
        switch (code) {
        case ABS_X:
            m_stickLX = normalizeAxis(value, m_lxRange.min, m_lxRange.max);
            axesDirty = true;
            break;
        case ABS_Y:
            m_stickLY = normalizeAxis(value, m_lyRange.min, m_lyRange.max);
            axesDirty = true;
            break;
        case ABS_RX:
            m_rightX = normalizeAxis(value, m_rxRange.min, m_rxRange.max);
            axesDirty = true;
            break;
        case ABS_RY:
            m_rightY = normalizeAxis(value, m_ryRange.min, m_ryRange.max);
            axesDirty = true;
            break;
        case ABS_HAT0X:
            m_dpadX = std::clamp(static_cast<double>(value), -1.0, 1.0);
            axesDirty = true;
            break;
        case ABS_HAT0Y:
            m_dpadY = std::clamp(static_cast<double>(value), -1.0, 1.0);
            axesDirty = true;
            break;
        case ABS_Z: {
            const double span = std::max(1.0, static_cast<double>(m_ltRange.max - m_ltRange.min));
            const bool down = (static_cast<double>(value - m_ltRange.min) / span) > 0.6;
            if (down && !m_ltPressed)
                emit prevBankRequested();
            m_ltPressed = down;
            break;
        }
        case ABS_RZ: {
            const double span = std::max(1.0, static_cast<double>(m_rtRange.max - m_rtRange.min));
            const bool down = (static_cast<double>(value - m_rtRange.min) / span) > 0.6;
            if (down && !m_rtPressed)
                emit nextBankRequested();
            m_rtPressed = down;
            break;
        }
        default:
            break;
        }
        if (axesDirty)
            emit axesChanged();
        return;
    }

    if (type == EV_KEY) {
        const bool down = value != 0;
        switch (code) {
        case BTN_SOUTH:
        case BTN_TRIGGER:
            if (m_buttonA != down) {
                m_buttonA = down;
                emit buttonsChanged();
            }
            break;
        case BTN_EAST:
        case BTN_THUMB:
            if (m_buttonB != down) {
                m_buttonB = down;
                emit buttonsChanged();
            }
            break;
        case BTN_WEST:
        case BTN_THUMB2:
            if (m_buttonC != down) {
                m_buttonC = down;
                emit buttonsChanged();
            }
            break;
        case BTN_NORTH:
            if (down)
                emit cycleSymmetryRequested();
            break;
        case BTN_TL:
            if (down)
                emit prevEffectRequested();
            break;
        case BTN_TR:
            if (down)
                emit nextEffectRequested();
            break;
        case BTN_TL2:
            if (down)
                emit prevBankRequested();
            break;
        case BTN_TR2:
            if (down)
                emit nextBankRequested();
            break;
        case BTN_START:
            if (down)
                emit toggleHudRequested();
            break;
        case BTN_SELECT:
            if (down)
                emit togglePauseRequested();
            break;
        case BTN_THUMBL:
            if (down)
                emit resetOverridesRequested();
            break;
        case BTN_THUMBR:
            if (down)
                emit randomEffectRequested();
            break;
        case BTN_DPAD_LEFT:
            m_dpadX = down ? -1.0 : 0.0;
            emit axesChanged();
            break;
        case BTN_DPAD_RIGHT:
            m_dpadX = down ? 1.0 : 0.0;
            emit axesChanged();
            break;
        case BTN_DPAD_UP:
            m_dpadY = down ? -1.0 : 0.0;
            emit axesChanged();
            break;
        case BTN_DPAD_DOWN:
            m_dpadY = down ? 1.0 : 0.0;
            emit axesChanged();
            break;
        default:
            break;
        }
    }
#else
    Q_UNUSED(type);
    Q_UNUSED(code);
    Q_UNUSED(value);
#endif
}
