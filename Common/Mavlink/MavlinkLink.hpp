/**
 * @file MavlinkLink.hpp
 * @brief Receives MAVLink over UDP on a background thread.
 */

#ifndef MAVLINK_LINK_HPP
#define MAVLINK_LINK_HPP

#include <cstdint>
#include <functional>
#include <stop_token>
#include <thread>
#include <mutex>
#include <optional>
#include <netinet/in.h>
#include "MavlinkParser.hpp"

/**
 * @class MavlinkLink
 * @brief Owns a UDP socket and the thread that reads MAVLink from it.
 *
 * Construction binds the socket and starts the receive thread; destruction
 * stops the thread and closes the socket. A link that exists is a running link,
 * so there is no start() to forget and no half-initialised state.
 *
 * Every datagram is fed to an internal MavlinkParser, and each complete
 * message is handed to the callback given at construction.
 */
class MavlinkLink
{
public:

    /**
     * @brief Callback invoked once per decoded message.
     *
     * It runs on the receive thread, not the caller's thread, so it must be
     * quick and must only touch thread-safe state.
     */
    using MessageHandler = std::function<void(const mavlink_message_t&)>;

    /**
     * @brief Binds a UDP socket on all interfaces and starts receiving.
     * @param port       Port to listen on, e.g. 14550 for SITL. Pass 0 to let the
     *                   kernel pick a free port; localPort() reports which one.
     * @param onMessage  Called for every message received.
     * @throws std::system_error if the socket cannot be created or bound,
     *         for example because the port is already in use.
     */
    MavlinkLink(uint16_t port, MessageHandler onMessage);

    /**
     * @brief Stops the receive thread, then closes the socket.
     *
     * Blocks for up to one poll timeout (100 ms) while the thread notices the stop request.
     */
    ~MavlinkLink();

    // A copy would share the socket and thread; the first one destroyed would close both
    MavlinkLink(const MavlinkLink&) = delete;
    MavlinkLink& operator=(const MavlinkLink&) = delete;

    /**
     * @brief Returns the port the socket is actually bound to.
     * @return The bound port; differs from the requested one when 0 was passed.
     */
    uint16_t localPort() const noexcept { return m_localPort; }

    /**
     * @brief Returns the address the vehicle's telemetry comes from.
     * @return The sender of the last datagram that held at least one valid
     *         MAVLink message, in network byte order; empty until one arrives.
     *
     * Commands will be sent back to this address. Safe to call from any thread:
     * the receive thread updates it under a mutex and this returns a copy.
     */
    std::optional<sockaddr_in> peer() const;

    /**
     * @brief Sends one message to the peer as a single UDP datagram.
     * @param msg  A packed message, e.g. from mavlink_msg_heartbeat_pack().
     * @return false if no peer is known yet or the datagram could not be sent.
     *
     * Sent from the same socket that receives, so the vehicle sees replies coming
     * from the port it already sends telemetry to. Garuda calls this only from the
     * Qt main thread: the pack functions share a global sequence counter, so a
     * single sending thread avoids races on it.
     */
    bool send(const mavlink_message_t& msg);

private:

    void receiveLoop(std::stop_token stop);

    int m_socket{-1};               ///< UDP socket file descriptor
    uint16_t m_localPort{};         ///< See localPort()
    MessageHandler m_onMessage;     ///< Callback given at construction
    MavlinkParser m_parser;         ///< Only used by the receive thread
    mutable std::mutex m_peerMutex;     ///< Guards m_peer; mutable so the const peer() can lock it
    std::optional<sockaddr_in> m_peer;  ///< See peer(); written by the receive thread, read by any thread
    std::jthread m_thread;          ///< Declared last: everything the thread uses is constructed before it starts
};

#endif // MAVLINK_LINK_HPP
