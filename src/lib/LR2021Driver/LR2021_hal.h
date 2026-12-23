#pragma once

#include "LR2021.h"

class LR2021Hal
{
public:
    static LR2021Hal *instance;

    LR2021Hal();

    void init();
    void enableInterrupts();
    void end();
    void reset(bool bootloader = false);

    uint16_t ICACHE_RAM_ATTR WriteCommand(uint16_t opcode, SX12XX_Radio_Number_t radioNumber, uint32_t timeout = 2000);
    uint16_t ICACHE_RAM_ATTR WriteCommand(uint16_t opcode, const uint8_t *buffer, uint8_t size, SX12XX_Radio_Number_t radioNumber, uint32_t timeout = 2000);

    uint16_t ICACHE_RAM_ATTR ReadCommand(uint8_t *buffer, uint8_t size, SX12XX_Radio_Number_t radioNumber, uint32_t timeout = 2000);

    bool ICACHE_RAM_ATTR WaitOnBusy(SX12XX_Radio_Number_t radioNumber, uint32_t wtimeoutUS = 2000U);

    static ICACHE_RAM_ATTR void dioISR_1();
    static ICACHE_RAM_ATTR void dioISR_2();
    void (*IsrCallback_1)(){};
    void (*IsrCallback_2)(){};

private:
    uint16_t pCommand = 0;
    // How long the next command waits for the previous one. The first one follows a reset, after which BUSY is
    // high for 230ms. It must not wait forever, or a missing radio hangs the boot instead of being detected.
    uint32_t pTimeout = 500000;
};
