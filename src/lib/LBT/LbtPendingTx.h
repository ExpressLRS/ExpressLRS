#pragma once

#include <stdint.h>

class LbtPendingTx
{
public:
    inline __attribute__((always_inline)) void start(uint32_t now, uint32_t duration)
    {
        started = now;
        timeout = duration;
        pending = true;
    }

    inline __attribute__((always_inline)) bool take(uint32_t now, bool force)
    {
        if (!pending || (!force && uint32_t(now - started) < timeout))
            return false;
        pending = false;
        return true;
    }

private:
    uint32_t started = 0;
    uint32_t timeout = 0;
    bool pending = false;
};
