#ifndef TELEMETRYPROVIDER_HPP
#define TELEMETRYPROVIDER_HPP

/**
 * @file TelemetryProvider.hpp
 * @brief Handles UDP networking and bridges telemetry data to the QML UI.
 */

#include <QObject>
#include <QThread>
#include <atomic>
#include <memory>
#include <QTimer>
#include "TelemetryData.hpp"
#include "SpscQueue.hpp"
#include "MavlinkLink.hpp"

/**
 * @class TelemetryProvider
 * @brief Bridges live MAVLink telemetry from the autopilot to the QML UI.
 *
 * Owns a MavlinkLink listening on the telemetry port (14550 for SITL). Its receive
 * thread decodes the messages the Dashboard shows into a TelemetryPacket snapshot and
 * hands it to the Qt main thread through a lock-free SPSC queue. Exposes the values
 * as QML-bindable properties and provides sendCommand() for GCS control input.
 */
class TelemetryProvider : public QObject
{
    Q_OBJECT

    /**
     * @property TelemetryProvider::altitude
     * @brief Altitude of the drone above ground in metres, updated at 10Hz.
     */
    Q_PROPERTY(float altitude READ altitude NOTIFY altitudeChanged)

    /**
     * @property TelemetryProvider::velocity
     * @brief Vertical velocity of the drone in m/s, updated at 10Hz.
     */
    Q_PROPERTY(float velocity READ velocity NOTIFY velocityChanged)

    /**
     * @property TelemetryProvider::battery
     * @brief Remaining battery charge as a percentage (0–100), updated at 10Hz.
     */
    Q_PROPERTY(int battery READ battery NOTIFY batteryChanged)

    /**
     * @property TelemetryProvider::flightState
     * @brief Current flight state machine value as an integer (maps to FlightState enum).
     */
    Q_PROPERTY(int flightState READ flightState NOTIFY flightStateChanged)

    /**
     * @property TelemetryProvider::latitude
     * @brief Current latitude value as degrees.
     */
    Q_PROPERTY(float latitude READ latitude NOTIFY latitudeChanged)

    /**
     * @property TelemetryProvider::longitude
     * @brief Current longitude value as degrees.
     */
    Q_PROPERTY(float longitude READ longitude NOTIFY longitudeChanged)

    /**
     * @property TelemetryProvider::roll
     * @brief Roll angle in degrees (positive = right wing down), updated at 10Hz.
     */
    Q_PROPERTY(float roll READ roll NOTIFY rollChanged)

    /**
     * @property TelemetryProvider::pitch
     * @brief Pitch angle in degrees (positive = nose up), updated at 10Hz.
     */
    Q_PROPERTY(float pitch READ pitch NOTIFY pitchChanged)

    /**
     * @property TelemetryProvider::yaw
     * @brief Yaw/heading in degrees (0–360, clockwise from north), updated at 10Hz.
     */
    Q_PROPERTY(float yaw READ yaw NOTIFY yawChanged)

    /**
     * @property TelemetryProvider::batteryVoltage
     * @brief Battery cell voltage in volts (3.0V empty → 4.2V full), updated at 10Hz.
     */
    Q_PROPERTY(float batteryVoltage READ batteryVoltage NOTIFY batteryVoltageChanged)

    /**
     * @property TelemetryProvider::flightMode
     * @brief Current autopilot control mode as an integer (maps to FlightMode enum).
     */
    Q_PROPERTY(int flightMode READ flightMode NOTIFY flightModeChanged)

public:
    /**
     * @brief Constructs the TelemetryProvider and initialises internal state.
     * @param parent Optional Qt parent object.
     */
    explicit TelemetryProvider(QObject *parent = nullptr);
    ~TelemetryProvider();

    /**
     * @brief Returns the current altitude of the UAV in metres.
     * @return Current altitude as a float.
     */
    float altitude() const { return m_latest.altitude; }

    /**
     * @brief Returns the current vertical velocity of the UAV in m/s.
     * @return Current velocity as a float.
     */
    float velocity() const { return m_latest.velocity; }

    /**
     * @brief Returns the current battery level as a percentage.
     * @return Battery percentage as an int (0–100).
     */
    int battery() const { return m_latest.battery_pct; }

    /**
     * @brief Returns the current latitude in degrees.
     * @return latitude in degrees.
     */
    float latitude() const { return m_latest.latitude; }

    /**
     * @brief Returns the current longitude in degrees.
     * @return longitude in degrees.
     */
    float longitude() const { return m_latest.longitude; }

    /**
     * @brief Turns a Dashboard button into the MAVLink COMMAND_LONG(s) ArduPilot expects.
     *
     * ARM also switches to GUIDED first, because ArduCopter only accepts TAKEOFF in GUIDED.
     * Fire-and-forget for now: the COMMAND_ACK is not checked yet.
     * @param type CommandType value cast to int (QML can only pass plain ints).
     * @param param Optional float parameter (target altitude in metres for TAKEOFF).
     */
    Q_INVOKABLE void sendCommand(int type, float param = 0.0f);

    /**
     * @brief Sets the UDP port this provider listens on for incoming telemetry.
     * @param port Port number.
     */
    void setTelemetryPort(uint16_t port){ m_telemetryPort = port; }

    /**
     * @brief Starts the background UDP receiver thread.
     */
    void start();

    /**
     * @brief Stops the background UDP receiver thread and joins it.
     */
    void stop();

    /**
     * @brief Returns the current flight state as an integer.
     * @return Integer representation of the FlightState enum value.
     */
    int flightState() const;

    /**
     * @brief Returns roll angle in degrees (positive = right wing down).
     * @return Roll as a float.
     */
    float roll() const { return m_latest.roll; }

    /**
     * @brief Returns pitch angle in degrees (positive = nose up).
     * @return Pitch as a float.
     */
    float pitch() const { return m_latest.pitch; }

    /**
     * @brief Returns yaw/heading in degrees (0–360, clockwise from north).
     * @return Yaw as a float.
     */
    float yaw() const { return m_latest.yaw; }

    /**
     * @brief Returns battery voltage in volts (3.0V empty → 4.2V full).
     * @return Voltage as a float.
     */
    float batteryVoltage() const { return m_latest.battery_voltage; }

    /**
     * @brief Returns the current autopilot mode as an integer (maps to FlightMode enum).
     * @return Flight mode as an int.
     */
    int flightMode() const { return static_cast<int>(m_latest.flight_mode); }

signals:
    /**
     * @brief Emitted when the altitude value changes in the latest telemetry packet.
     */
    void altitudeChanged();

    /**
     * @brief Emitted when the velocity value changes in the latest telemetry packet.
     */
    void velocityChanged();

    /**
     * @brief Emitted when the battery level changes in the latest telemetry packet.
     */
    void batteryChanged();

    /**
     * @brief Emitted when the flight state changes in the latest telemetry packet.
     */
    void flightStateChanged();

    /**
     * @brief Emitted when latitude changes in the latest telemetry packet
     */
    void latitudeChanged();

    /**
     * @brief Emitted when longitude changes in the latest telemetry packet
     */
    void longitudeChanged();

    /**
     * @brief Emitted when either latitude or longitude changes — to update map position.
     */
    void positionChanged();

    /**
     * @brief Emitted when roll angle changes in the latest telemetry packet.
     */
    void rollChanged();

    /**
     * @brief Emitted when pitch angle changes in the latest telemetry packet.
     */
    void pitchChanged();

    /**
     * @brief Emitted when yaw/heading changes in the latest telemetry packet.
     */
    void yawChanged();

    /**
     * @brief Emitted when battery voltage changes in the latest telemetry packet.
     */
    void batteryVoltageChanged();

    /**
     * @brief Emitted when the autopilot flight mode changes in the latest telemetry packet.
     */
    void flightModeChanged();

private slots:

    /**
     * @brief Drains the SPSC queue on the Qt main thread and emits change signals.
     *
     * Called via QMetaObject::invokeMethod (QueuedConnection) from the link's receive thread
     * each time a snapshot is pushed. Runs entirely on the Qt main thread — no mutex needed.
     */
    void processQueue();

private:

    /**
     * @brief Folds one MAVLink message into m_rxState and queues a snapshot for the UI.
     *
     * Runs on the MavlinkLink receive thread, not the Qt thread: deliberately a plain
     * function, not a slot, so it never touches m_latest or any QObject state directly.
     */
    void onMavlinkMessage(const mavlink_message_t& msg);

    /**
     * @brief Sends a GCS HEARTBEAT; called every second by m_heartbeatTimer.
     *
     * ArduPilot uses it to know a ground station is connected (GCS failsafe), and
     * MAVProxy learns our address from it. Silently skipped before start().
     */
    void sendHeartbeat();

    /**
     * @brief Packs and sends one COMMAND_LONG to the autopilot (sysid 1, compid 1).
     *
     * Only the parameters our buttons need are exposed; param3-6 are always 0.
     * Must be called on the Qt main thread: it is the only sender, so no TX locking is needed.
     * @param command MAV_CMD_* id.
     * @param p1 param1 (e.g. 1 = arm / 0 = disarm, or base mode for DO_SET_MODE).
     * @param p2 param2 (e.g. custom mode number, or the force-disarm magic value).
     * @param p7 param7 (e.g. takeoff altitude in metres).
     */
    void sendCommandLong(uint16_t command, float p1 = 0, float p2 = 0, float p7 = 0);

    // {} zero-initialises the packets: without it every field holds garbage until its message arrives
    TelemetryPacket                 m_latest{};     ///< Shown values; Qt main thread only
    TelemetryPacket                 m_rxState{};    ///< Values being assembled; receive thread only
    SpscQueue<TelemetryPacket, 4>   m_queue;        ///< The only bridge between the two threads
    std::unique_ptr<MavlinkLink>    m_link;         ///< Created in start(), destroyed in stop(); after the members its callback uses
    uint16_t                        m_telemetryPort{14550};   ///< MAVProxy's default --out port
    static constexpr uint8_t        kGcsSystemId = 255;       ///< Conventional GCS sysid; must differ from the vehicle's 1
    static constexpr float          kForceArmDisarm = 21196.0f; ///< ArduPilot magic param2: disarm even while flying
    QTimer                          m_heartbeatTimer{};       ///< Fires sendHeartbeat() at 1 Hz on the Qt main thread
};

#endif // TELEMETRYPROVIDER_HPP
