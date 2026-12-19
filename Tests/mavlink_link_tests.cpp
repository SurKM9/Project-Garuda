#include <gtest/gtest.h>
#include <chrono>
#include <future>
#include <arpa/inet.h>    // htons, htonl
#include <netinet/in.h>   // sockaddr_in, INADDR_LOOPBACK
#include <sys/socket.h>   // socket, sendto
#include <unistd.h>       // close
#include "MavlinkLink.hpp"

// Sends msg as one UDP datagram from a separate socket, the way MAVProxy would
static void sendDatagram(uint16_t port, const mavlink_message_t& msg)
{
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN] = {};
    const uint16_t len = mavlink_msg_to_send_buffer(buffer, &msg);

    const int sock = socket(AF_INET, SOCK_DGRAM, 0);
    ASSERT_GE(sock, 0);

    // Network byte order (htons/htonl): the protocol puts the most significant byte first, x86 last
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    dest.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    const ssize_t sent = sendto(sock, buffer, len, 0,
        reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));

    // Close before asserting: a failed ASSERT returns from this helper and would leak the socket
    close(sock);
    ASSERT_EQ(sent, len);
}

// A datagram sent to the bound port comes out of the callback as a decoded message
TEST(MavlinkLinkTests, ReceivesFrameSentOverLoopback)
{
    // Declared before the link so it outlives it: the receive thread uses it until the link is destroyed
    std::promise<mavlink_message_t> received;
    auto future = received.get_future();

    // Port 0: the kernel picks a free port, so the test never clashes with a running SITL or another CI job
    MavlinkLink link(0, [&received](const mavlink_message_t& msg) {
        received.set_value(msg);
    });

    ASSERT_NE(link.localPort(), 0);

    mavlink_message_t tx;
    mavlink_msg_heartbeat_pack(1, 1, &tx, MAV_TYPE_QUADROTOR,
        MAV_AUTOPILOT_ARDUPILOTMEGA, 0, 0, MAV_STATE_STANDBY);
    sendDatagram(link.localPort(), tx);

    // A broken link fails after one second instead of hanging the whole test run
    ASSERT_EQ(future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
    EXPECT_EQ(future.get().msgid, MAVLINK_MSG_ID_HEARTBEAT);
}
