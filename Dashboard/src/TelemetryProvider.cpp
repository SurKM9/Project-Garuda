#include "TelemetryProvider.hpp"
#include <QDebug>

TelemetryProvider::TelemetryProvider(QObject *parent) : QObject(parent)
{
    // QTimer fires on the thread that owns it (the Qt main thread), so every send stays on one thread
    connect(&m_heartbeatTimer, &QTimer::timeout, this, &TelemetryProvider::sendHeartbeat);
}

TelemetryProvider::~TelemetryProvider()
{
    stop();
}

void TelemetryProvider::start()
{
    // Constructing the link binds the port and starts its receive thread; it throws
    // std::system_error if the port is taken (e.g. another GCS already listens on 14550)
    m_link = std::make_unique<MavlinkLink>(m_telemetryPort,
        [this](const mavlink_message_t& msg) { onMavlinkMessage(msg); });

    // 1 Hz is the MAVLink convention; ArduPilot treats a few missed beats as "GCS lost"
    m_heartbeatTimer.start(1000);
}

void TelemetryProvider::stop()
{
    // Stop the timer first so no heartbeat fires while the link is being torn down
    m_heartbeatTimer.stop();

    // Destroying the link stops and joins its thread, so no callback can run after this
    m_link.reset();
}

void TelemetryProvider::sendCommand(int type, float param)
{
    switch(static_cast<CommandType>(type))
    {
        case CommandType::DISARM:
            sendCommandLong(MAV_CMD_COMPONENT_ARM_DISARM, 0);
            break;
        case CommandType::ARM:
            // GUIDED (custom mode 4) first: TAKEOFF is rejected in any other mode.
            // ArduPilot handles the two commands in order, so no need to wait in between.
            sendCommandLong(MAV_CMD_DO_SET_MODE, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 4);
            sendCommandLong(MAV_CMD_COMPONENT_ARM_DISARM, 1);
            break;
        case CommandType::TAKEOFF:
            // Altitude goes in param7 (the "z" slot of COMMAND_LONG); only works on the ground
            sendCommandLong(MAV_CMD_NAV_TAKEOFF, 0, 0, param);
            break;
        case CommandType::LAND:
            // LAND is a flight mode (custom mode 9), not a command; it disarms itself on touchdown
            sendCommandLong(MAV_CMD_DO_SET_MODE, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 9);
            break;
        case CommandType::EMERGENCY_STOP:
            // Kill switch: the magic value makes ArduPilot disarm even in the air, so the drone falls
            sendCommandLong(MAV_CMD_COMPONENT_ARM_DISARM, 0, kForceArmDisarm);
            break;
        default:
            // NONE or an unknown int from QML: send nothing
            break;
    }
}

int TelemetryProvider::flightState() const
{
    return static_cast<int>(m_latest.state);
}

void TelemetryProvider::processQueue()
{
    TelemetryPacket incoming;

    // drain all available packets - keep only the latest if multiple arrived between ticks
    while(m_queue.pop(incoming))
    {
        bool altChanged = (m_latest.altitude != incoming.altitude);
        bool velChanged = (m_latest.velocity != incoming.velocity);
        bool batChanged = (m_latest.battery_pct != incoming.battery_pct);
        bool stateChanged = (m_latest.state != incoming.state);
        bool latChanged = (m_latest.latitude != incoming.latitude);
        bool lonChanged = (m_latest.longitude != incoming.longitude);
        bool rollUpdated = (m_latest.roll != incoming.roll);
        bool pitchUpdated = (m_latest.pitch != incoming.pitch);
        bool yawUpdated = (m_latest.yaw != incoming.yaw);
        bool voltChanged = (m_latest.battery_voltage != incoming.battery_voltage);
        bool modeChanged = (m_latest.flight_mode != incoming.flight_mode);

        m_latest = incoming;

        if (altChanged) emit altitudeChanged();
        if (velChanged) emit velocityChanged();
        if (batChanged) emit batteryChanged();
        if (stateChanged) emit flightStateChanged();
        if (latChanged) emit latitudeChanged();
        if (lonChanged) emit longitudeChanged();
        if (latChanged || lonChanged) emit positionChanged();
        if (rollUpdated) emit rollChanged();
        if (pitchUpdated) emit pitchChanged();
        if (yawUpdated) emit yawChanged();
        if (voltChanged) emit batteryVoltageChanged();
        if (modeChanged) emit flightModeChanged();
    }
}

void TelemetryProvider::onMavlinkMessage(const mavlink_message_t& msg)
{
    switch(msg.msgid)
    {
        // MAVLink sends compact units; the Dashboard shows readable ones
        case MAVLINK_MSG_ID_ATTITUDE:
        {
            mavlink_attitude_t att;
            mavlink_msg_attitude_decode(&msg, &att);
            m_rxState.roll  = att.roll  * 180.0f / M_PI;
            m_rxState.pitch = att.pitch * 180.0f / M_PI;
            // Yaw arrives as -180..180; the compass rose expects 0..360
            float yaw = att.yaw * 180.0f / M_PI;
            m_rxState.yaw = yaw < 0.0f ? yaw + 360.0f : yaw;
            break;
        }
        case MAVLINK_MSG_ID_GLOBAL_POSITION_INT:
        {
            mavlink_global_position_int_t pos;
            mavlink_msg_global_position_int_decode(&msg, &pos);
            // Degrees * 1e7 as integers; relative_alt is millimetres above the takeoff point
            // (alt would be above sea level, ~584 m at SITL's default location)
            m_rxState.latitude  = pos.lat / 1e7f;
            m_rxState.longitude = pos.lon / 1e7f;
            m_rxState.altitude  = pos.relative_alt / 1000.0f;
            break;
        }
        case MAVLINK_MSG_ID_VFR_HUD:
        {
            mavlink_vfr_hud_t hud;
            mavlink_msg_vfr_hud_decode(&msg, &hud);
            // TelemetryPacket::velocity means vertical speed, which is exactly climb
            m_rxState.velocity = hud.climb;
            break;
        }
        case MAVLINK_MSG_ID_SYS_STATUS:
        {
            mavlink_sys_status_t sys;
            mavlink_msg_sys_status_decode(&msg, &sys);
            // Millivolts for the whole pack (~12.6 V for 3 cells in SITL, not one cell);
            // battery_remaining is -1 when the autopilot doesn't know
            m_rxState.battery_voltage = sys.voltage_battery / 1000.0f;
            m_rxState.battery_pct = sys.battery_remaining < 0 ? 0 : sys.battery_remaining;
            break;
        }
        case MAVLINK_MSG_ID_HEARTBEAT:
        {
            // Other components (MAVProxy, cameras, gimbals) send heartbeats too;
            // only the autopilot's says whether the motors are armed
            if(msg.compid != MAV_COMP_ID_AUTOPILOT1)
            {
                return;
            }
            mavlink_heartbeat_t hb;
            mavlink_msg_heartbeat_decode(&msg, &hb);
            // Bit 7 (128) of base_mode is the armed flag. The state drives which Dashboard
            // buttons are enabled; "in the air" is approximated as more than 1 m above takeoff.
            const bool armed = hb.base_mode & MAV_MODE_FLAG_SAFETY_ARMED;
            if(!armed)                           m_rxState.state = FlightState::IDLE;
            else if(m_rxState.altitude > 1.0f)   m_rxState.state = FlightState::FLYING;
            else                                 m_rxState.state = FlightState::ARMED;
            break;
        }
        default:
            return;   // not a message the Dashboard shows
    }

    // Snapshot to the Qt thread. If the 4-slot queue is full the push is skipped;
    // the next message, milliseconds later, carries newer state anyway.
    m_queue.push(m_rxState);
    QMetaObject::invokeMethod(this, "processQueue", Qt::QueuedConnection);
}

void TelemetryProvider::sendHeartbeat()
{
    if(!m_link)
    {
        return;
    }

    mavlink_message_t msg;
    // MAV_TYPE_GCS + MAV_AUTOPILOT_INVALID mark us as a ground station, not a vehicle;
    // base/custom mode are 0 because a GCS has no flight mode
    mavlink_msg_heartbeat_pack(kGcsSystemId, MAV_COMP_ID_MISSIONPLANNER, &msg, MAV_TYPE_GCS,
                                    MAV_AUTOPILOT_INVALID, 0, 0, MAV_STATE_ACTIVE);

    // Returns false until the first message tells us the peer's address; the next beat retries
    m_link->send(msg);
}

void TelemetryProvider::sendCommandLong(uint16_t command, float p1, float p2, float p7)
{
    if(!m_link)
    {
        return;
    }

    mavlink_message_t msg;
    // Target sysid 1 / compid 1 is the SITL autopilot. Confirmation 0 = first attempt;
    // the ACK/retry step will bump it on resends.
    mavlink_msg_command_long_pack(kGcsSystemId, MAV_COMP_ID_MISSIONPLANNER, &msg,
                                1, MAV_COMP_ID_AUTOPILOT1, command, 0, p1, p2,
                                0, 0, 0, 0, p7);
    m_link->send(msg);
}
