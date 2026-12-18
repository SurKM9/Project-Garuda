#include "MavlinkParser.hpp"

std::vector<mavlink_message_t> MavlinkParser::feed(std::span<const uint8_t> bytes)
{
    std::vector<mavlink_message_t> result;

    // Outputs of the library call. rx only holds a valid message when framing is OK.
    mavlink_message_t rx;
    mavlink_status_t outStatus;

    // True while the parser is between frames and hunting for a start marker
    auto isWaitingForFrame = [this]{
        return m_status.parse_state == MAVLINK_PARSE_STATE_IDLE ||
               m_status.parse_state == MAVLINK_PARSE_STATE_UNINIT;
    };

    for(uint8_t byte : bytes)
    {
        // A byte that leaves a waiting parser still waiting was not a start marker, so it is noise.
        // Checking before AND after keeps the last byte of a frame (mid-frame -> idle) from being counted.
        const bool wasWaiting = isWaitingForFrame();
        auto framing = mavlink_frame_char_buffer(&m_message, &m_status, byte, &rx, &outStatus);
        if(wasWaiting && isWaitingForFrame())
        {
            m_droppedBytes++;
        }

        switch(framing)
        {
            case MAVLINK_FRAMING_OK:
            {
                // Copy now: rx is overwritten when the next frame in this chunk completes
                result.push_back(rx);

                // Each sender has its own sequence counter, so gaps are tracked per (sysid, compid).
                // find() rather than operator[]: an unknown sender must not get a fake "last seq 0".
                const auto key = std::make_pair(rx.sysid, rx.compid);
                auto it = m_senderSeq.find(key);
                if(it != m_senderSeq.end())
                {
                    // uint8_t arithmetic wraps modulo 256, so 255 -> 0 needs no special case
                    const uint8_t last = it->second;
                    const uint8_t expected = static_cast<uint8_t>(last + 1);
                    const uint8_t gap = static_cast<uint8_t>(rx.seq - expected);

                    // Read as signed: 1..127 means the sequence moved forward past lost messages,
                    // 128..255 means it went backwards (reboot, reordering), which is a resync, not a loss
                    if(static_cast<int8_t>(gap) > 0)
                    {
                        m_lostMessages += gap;
                    }
                }

                // Always store: the first message from a sender sets its baseline, and after a resync
                // the next message is compared against the new position
                m_senderSeq[key] = rx.seq;
                break;
            }
            case MAVLINK_FRAMING_BAD_CRC:
            {
                m_badCrcCount++;
                break;
            }
            default:
                // INCOMPLETE: still collecting bytes. BAD_SIGNATURE: signing is not used on this link.
                break;
        }
    }

    return result;
}
