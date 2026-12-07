#include "RXEndpoint.h"

#if !defined(UNIT_TEST)
#include "common.h"
#include "config.h"
#include "rxtx_intf.h"
#if defined(PLATFORM_ESP32)
#include "devMSPVTX.h"
#include "devVTXSPI.h"
#include "freqTable.h"
#endif
#include "logging.h"
#include "RXOTAConnector.h"

extern void reset_into_bootloader();
extern RXOTAConnector otaConnector;

RXEndpoint::RXEndpoint()
    : RxTxEndpoint(CRSF_ADDRESS_CRSF_RECEIVER)
{
}

/**
 * Handle any non-CRSF commands that we receive
 * @param message
 * @return
 */
bool RXEndpoint::handleRaw(const CRSFConnector *connector, const crsf_header_t *message)
{
    if (message->sync_byte == CRSF_ADDRESS_CRSF_RECEIVER && message->frame_size >= 4 && message->type == CRSF_FRAMETYPE_COMMAND)
    {
        // These commands come from the FC (passthrough/configurator), drop them if received over the air
        if (connector == &otaConnector)
        {
            return true;
        }
        uint8_t *payload = (uint8_t *)message + sizeof(crsf_header_t);
        const bool isBootloader = payload[0] == 'b' && payload[1] == 'l';
        const bool isBind = payload[0] == 'b' && payload[1] == 'd';
        const bool isModelId = payload[0] == 'm' && payload[1] == 'm';
        if (!isBootloader && !isBind && !isModelId)
        {
            return false;
        }

        // These are for flashing and setup, ignore them while there is a radio link
        if (connectionState == connected || connectionState == tentative)
        {
            return true;
        }

        // Non CRSF, dest=b src=l -> reboot to bootloader
        if (isBootloader)
        {
            reset_into_bootloader();
        }
        else if (isBind)
        {
            EnterBindingModeSafely();
        }
        else
        {
            config.SetModelId(payload[2]);
        }
        return true;
    }
    return false;
}

void RXEndpoint::handleMessage(const crsf_header_t *message)
{
    const auto extMessage = (crsf_ext_header_t *)message;

    if (handleRxTxMessage(message))
    {
        return;
    }
    else if (message->type == CRSF_FRAMETYPE_COMMAND && extMessage->payload[0] == CRSF_COMMAND_SUBCMD_RX && extMessage->payload[1] == CRSF_COMMAND_SUBCMD_RX_BIND)
    {
        EnterBindingModeSafely();
    }
#if defined(PLATFORM_ESP32)
    else if (message->type == CRSF_FRAMETYPE_MSP_RESP)
    {
        mspVtxProcessPacket((uint8_t *)message);
    }
    else if (OPT_HAS_VTX_SPI && message->type == CRSF_FRAMETYPE_MSP_WRITE && extMessage->payload[2] == MSP_SET_VTX_CONFIG)
    {
        const uint16_t freq = getFreqByIdx(extMessage->payload[3]);
        if (freq == 0)
        {
            return; // invalid band/channel index
        }
        vtxSPIFrequency = freq;
        if (extMessage->payload[1] >= 4) // If packet has 4 bytes it also contains power idx and pitmode.
        {
            vtxSPIPowerIdx = extMessage->payload[5];
            vtxSPIPitmode = extMessage->payload[6];
        }
        devicesTriggerEvent(EVENT_VTX_CHANGE);
    }
#endif
    else if (message->type == CRSF_FRAMETYPE_DEVICE_PING ||
             message->type == CRSF_FRAMETYPE_PARAMETER_READ ||
             message->type == CRSF_FRAMETYPE_PARAMETER_WRITE)
    {
        parameterUpdateReq(
            extMessage->orig_addr,
            extMessage->type,
            extMessage->payload[0],  // parameter index
            extMessage->payload + 1  // start of parameter payload
        );
    }
}
#endif
