#pragma once

#include "ESPSDRDriver.h"
#include "early_reply.h"
#include "common.h"
#include "FHSS.h"
#include "OTA.h"

/**
 * @brief The reply has to begin before the TOCK it belongs to, so prepare it REPLY_AHEAD packets ahead
 * @param alreadySent rx_main's alreadyTLMresp
 * @param send HandleSendDataDl
 * @return true if this packet's slot is a reply, prepared by an earlier call
 */
static bool ICACHE_RAM_ATTR PrepareReply(EarlyReplySender &sender, bool &alreadySent, bool (*send)())
{
    static uint8_t prepared, data; // A bit for every slot, the latest lowest
    const bool tlmSent = prepared >> (Radio.REPLY_AHEAD - 1) & 1;
    const uint8_t nonce = OtaNonce;
    const uint8_t hopIndex = FHSSptr;
    uint32_t freq = Radio.currFreq;

    // Pretend those packets are already here
    alreadySent = false;
    for (unsigned i = 0; i < Radio.REPLY_AHEAD; i++)
    {
        OtaNonce++;
        if (OtaNonce % ExpressLRS_currAirRate_Modparams->FHSShopInterval == 0)
            freq = FHSSgetNextFreq();
    }
    Radio.ReplyFreq = freq;
    // At 1:2 the ack for the previous reply isn't here yet: only every other reply carries data
    sender.tooEarly = OtaNonce % 4;
    prepared = prepared << 1 | send();
    data = data << 1 | (prepared & 1 && !sender.tooEarly);
    sender.waiting = data & ((1 << Radio.REPLY_AHEAD) - 1);
    sender.tooEarly = false;

    // Back to the current one
    OtaNonce = nonce;
    FHSSptr = hopIndex;
    alreadySent = tlmSent;

    return tlmSent;
}
