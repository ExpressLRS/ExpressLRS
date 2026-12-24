#include "HalfDuplex.h"

#if defined(PLATFORM_ESP32)
#include <hal/uart_ll.h>

static uint8_t uartTxSignal(uint8_t uartNum)
{
    switch (uartNum)
    {
#if SOC_UART_NUM > 2
    case 2:
        return U2TXD_OUT_IDX;
#endif
    case 1:
        return U1TXD_OUT_IDX;
    default:
        return U0TXD_OUT_IDX;
    }
}

static uint8_t uartRxSignal(uint8_t uartNum)
{
    switch (uartNum)
    {
#if SOC_UART_NUM > 2
    case 2:
        return U2RXD_IN_IDX;
#endif
    case 1:
        return U1RXD_IN_IDX;
    default:
        return U0RXD_IN_IDX;
    }
}

HalfDuplex::HalfDuplex(int8_t pin, uint8_t uartNum)
    : pin(pin), uartNum(uartNum), txSignal(uartTxSignal(uartNum)), rxSignal(uartRxSignal(uartNum))
{
}

HalfDuplex::~HalfDuplex()
{
    // Feed the RX input a constant high (idle) level instead of the pin
    pinMatrixInDetach(rxSignal, true, false);
}

void HalfDuplex::setTX() const
{
    pinMatrixInDetach(rxSignal, true, false); // Stop UART RX from hearing own TX
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    pinMatrixOutAttach(pin, txSignal, false, false);
}

void HalfDuplex::setRX() const
{
    pinMode(pin, INPUT_PULLUP);
    pinMatrixInAttach(pin, rxSignal, false);
}

bool HalfDuplex::isTxIdle() const
{
    return uart_ll_is_tx_idle(UART_LL_GET_HW(uartNum));
}
#endif
