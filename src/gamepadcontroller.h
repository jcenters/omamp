#pragma once

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <cstdint>
#include <memory>

// Zero-dependency Linux evdev gamepad controller for the Balam interactive visualizer.
// Watches /dev/input/event* for standard gamepads (Xbox, PlayStation, 8BitDo, Switch Pro,
// generic USB/BT controllers) and maps sticks, D-pad, triggers, and face buttons to Balam
// controls (inertial XY steering, A/B/C ADSR envelopes, bank/effect switching, symmetry).
class GamepadController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY connectedChanged)
    Q_PROPERTY(double leftX READ leftX NOTIFY axesChanged)
    Q_PROPERTY(double leftY READ leftY NOTIFY axesChanged)
    Q_PROPERTY(double rightX READ rightX NOTIFY axesChanged)
    Q_PROPERTY(double rightY READ rightY NOTIFY axesChanged)
    Q_PROPERTY(bool buttonA READ buttonA NOTIFY buttonsChanged)
    Q_PROPERTY(bool buttonB READ buttonB NOTIFY buttonsChanged)
    Q_PROPERTY(bool buttonC READ buttonC NOTIFY buttonsChanged)

public:
    explicit GamepadController(QObject *parent = nullptr);
    ~GamepadController() override;

    bool connected() const { return m_fd >= 0; }
    QString deviceName() const { return m_deviceName; }

    double leftX() const;
    double leftY() const;
    double rightX() const { return m_rightX; }
    double rightY() const { return m_rightY; }

    bool buttonA() const { return m_buttonA; }
    bool buttonB() const { return m_buttonB; }
    bool buttonC() const { return m_buttonC; }

    // Pure helpers exposed for deterministic offline unit tests.
    static double normalizeAxis(int32_t value, int32_t minVal, int32_t maxVal, double deadzone = 0.15);
    void injectTestEvent(uint16_t type, uint16_t code, int32_t value);

signals:
    void connectedChanged();
    void axesChanged();
    void buttonsChanged();

    void nextEffectRequested();
    void prevEffectRequested();
    void nextBankRequested();
    void prevBankRequested();
    void cycleSymmetryRequested();
    void toggleHudRequested();
    void togglePauseRequested();
    void resetOverridesRequested();
    void randomEffectRequested();

private:
    struct AxisRange {
        int32_t min = -32768;
        int32_t max = 32767;
    };

    void scanForGamepad();
    void closeDevice();
    void readEvents();
    void handleEvent(uint16_t type, uint16_t code, int32_t value);
    bool isGamepadDevice(int fd) const;

    int m_fd = -1;
    QString m_devicePath;
    QString m_deviceName;
    std::unique_ptr<QSocketNotifier> m_notifier;
    QTimer m_scanTimer;

    AxisRange m_lxRange, m_lyRange, m_rxRange, m_ryRange, m_ltRange, m_rtRange;
    double m_stickLX = 0.0;
    double m_stickLY = 0.0;
    double m_dpadX = 0.0;
    double m_dpadY = 0.0;
    double m_rightX = 0.0;
    double m_rightY = 0.0;

    bool m_buttonA = false;
    bool m_buttonB = false;
    bool m_buttonC = false;
    bool m_ltPressed = false;
    bool m_rtPressed = false;
};
