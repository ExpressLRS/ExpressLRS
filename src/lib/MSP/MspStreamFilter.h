#pragma once

#include <cstdint>
#include <cstring>

/**
 * @brief Splits complete MSPv2 packets out of a byte stream that also carries other data (MAVLink).
 *
 * The TX backpack sends MSP (head tracking, version, VTX config...) and raw MAVLink over the same serial
 * port. Only the MAVLink part may go into the uplink FIFO: head tracking alone is 50 packets/s of 15 bytes,
 * more than most packet rates can carry uplink, so it fills the FIFO and stalls reading from the backpack.
 *
 * Bytes that may be the start of an MSP packet are held back. They are dropped once the packet is complete
 * and its CRC matches; otherwise they are passed on unchanged and in order.
 */
class MspStreamFilter
{
public:
    static constexpr uint16_t HEADER_LEN = 8;   // '$' 'X' type flags function(2) size(2)
    static constexpr uint16_t MAX_PAYLOAD = 64; // MSP_PORT_INBUF_SIZE, larger packets are not ours
    static constexpr uint16_t MAX_HELD = HEADER_LEN + MAX_PAYLOAD + 1;

    /// @brief Number of bytes held back, these may still be passed on by a later call
    uint16_t held() const { return count; }

    /**
     * @brief Process one byte
     * @param c the received byte
     * @param out receives the bytes to pass on, must have room for MAX_HELD bytes
     * @return the number of bytes written to out
     */
    uint16_t process(const uint8_t c, uint8_t *out)
    {
        uint16_t outLen = 0;
        buf[count++] = c;
        // Not a packet after all: pass on the first byte and look for a packet start in the rest
        while (count > 0)
        {
            const match_e match = check();
            if (match == PARTIAL)
                break;
            if (match == COMPLETE)
            {
                // There may be more data behind a packet that was only found after passing on the bytes before it
                const uint16_t total = packetLength();
                count -= total;
                memmove(buf, buf + total, count);
                continue;
            }
            out[outLen++] = buf[0];
            memmove(buf, buf + 1, --count);
        }
        return outLen;
    }

    /// @brief Pass on everything held back, for when the rest of a packet did not arrive
    uint16_t flush(uint8_t *out)
    {
        const uint16_t outLen = count;
        memcpy(out, buf, count);
        count = 0;
        return outLen;
    }

private:
    enum match_e { NONE, PARTIAL, COMPLETE };

    uint8_t buf[MAX_HELD];
    uint16_t count = 0;

    static uint8_t crc8(uint8_t crc, const uint8_t c)
    {
        crc ^= c;
        for (uint8_t i = 0; i < 8; ++i)
            crc = (crc & 0x80) ? (crc << 1) ^ 0xD5 : crc << 1;
        return crc;
    }

    /// @brief Length of the packet at the start of buf, needs a complete header
    uint16_t packetLength() const
    {
        return HEADER_LEN + (buf[6] | (buf[7] << 8)) + 1;
    }

    match_e check() const
    {
        if (buf[0] != '$')
            return NONE;
        if (count > 1 && buf[1] != 'X')
            return NONE;
        if (count > 2 && buf[2] != '<' && buf[2] != '>')
            return NONE;
        if (count < HEADER_LEN)
            return PARTIAL;
        const uint16_t payloadSize = buf[6] | (buf[7] << 8);
        if (payloadSize > MAX_PAYLOAD)
            return NONE;
        const uint16_t total = packetLength();
        if (count < total)
            return PARTIAL;
        uint8_t crc = 0;
        for (uint16_t i = 3; i < total - 1; ++i)
            crc = crc8(crc, buf[i]);
        return crc == buf[total - 1] ? COMPLETE : NONE;
    }
};
