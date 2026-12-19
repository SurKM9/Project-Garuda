#include "MavlinkLink.hpp"
#include <array>
#include <cerrno>
#include <span>
#include <system_error>
#include <utility>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

MavlinkLink::MavlinkLink(uint16_t port, MessageHandler onMessage) :
    m_onMessage(std::move(onMessage))
{
    m_socket = socket(AF_INET, SOCK_DGRAM, 0);
    if(m_socket < 0)
    {
        throw std::system_error(errno, std::generic_category(), "socket");
    }

    // INADDR_ANY accepts datagrams on every interface: loopback for SITL, Wi-Fi for a real telemetry radio
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    // A throwing constructor never runs the destructor, so the socket must be closed here.
    // errno is saved first because close() may overwrite it.
    if(bind(m_socket, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        const int err = errno;
        close(m_socket);
        throw std::system_error(err, std::generic_category(), "bind");
    }

    // With port 0 the kernel chose the port; read it back so callers know where to send
    socklen_t len = sizeof(addr);
    if(getsockname(m_socket, reinterpret_cast<sockaddr*>(&addr), &len) < 0)
    {
        const int err = errno;
        close(m_socket);
        throw std::system_error(err, std::generic_category(), "getsockname");
    }
    m_localPort = ntohs(addr.sin_port);

    // Started last, once the socket, parser and callback are ready.
    // A lambda because jthread passes the stop_token first, and a member function needs `this` first.
    m_thread = std::jthread([this](std::stop_token stop) { receiveLoop(stop); });
}

MavlinkLink::~MavlinkLink()
{
    // Stop and join explicitly: m_thread's own destructor would only run after this body,
    // and the socket must not be closed while the thread may still be reading from it
    m_thread.request_stop();
    if(m_thread.joinable())
    {
        m_thread.join();
    }

    close(m_socket);
}

void MavlinkLink::receiveLoop(std::stop_token stop)
{
    // A UDP datagram can hold up to ~64 KiB; anything that doesn't fit is silently cut off
    std::array<uint8_t, 65536> buffer;
    pollfd pfd{m_socket, POLLIN, 0};

    while(!stop.stop_requested())
    {
        // Sleep until data arrives or 100 ms pass, whichever comes first.
        // The timeout is what lets the thread notice a stop request without any extra wake-up mechanism.
        const int ready = poll(&pfd, 1, 100);
        if(ready <= 0)
        {
            // 0: timeout, -1: interrupted by a signal. Either way, check stop and wait again.
            continue;
        }

        const ssize_t n = recvfrom(m_socket, buffer.data(), buffer.size(), 0, nullptr, nullptr);
        if(n <= 0)
        {
            continue;
        }

        // n > 0 here, so the cast to the unsigned size std::span expects is safe
        for(const auto& msg : m_parser.feed(std::span<const uint8_t>(buffer.data(), static_cast<size_t>(n))))
        {
            m_onMessage(msg);
        }
    }
}
