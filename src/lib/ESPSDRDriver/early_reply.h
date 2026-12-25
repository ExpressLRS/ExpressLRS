#pragma once

#include <cstring>
#include "stubborn_sender.h"
#include "stubborn_receiver.h"

/**
 * This radio's replies are prepared one packet ahead. The packet that comes in meanwhile carries an ack that is too
 * late for the reply: at a telemetry ratio of 1:2 always, as there is no other packet in between.
 */
class EarlyReplySender : public StubbornSender
{
public:
    bool tooEarly = false;  // The ack for the previous reply can't be here yet: send no data in this one
    bool waiting = false;   // A chunk is prepared but not sent: an ack now belongs to an older one

    bool IsActive() const { return !tooEarly && StubbornSender::IsActive(); }

    uint8_t GetCurrentPayload(uint8_t *outData, uint8_t maxLen)
    {
        // The receiver expects lastIndex or the one after it, and ignores others
        if (tooEarly)
            return lastIndex < 4 ? 6 : 2;
        const uint8_t index = StubbornSender::GetCurrentPayload(outData, maxLen);
        if (index == 1 || index == lastIndex + 1)
            lastIndex = index;
        return index;
    }

    void ConfirmCurrentPayload(bool confirmValue)
    {
        if (!waiting)
            StubbornSender::ConfirmCurrentPayload(confirmValue);
    }

private:
    uint8_t lastIndex = 0;
};

/**
 * The sender repeats a chunk until our ack is there. Repeats of a first chunk or a resync would flip the ack back
 */
class EarlyReplyReceiver : public StubbornReceiver
{
public:
    void setMaxPackageIndex(uint8_t maxPackageIndex)
    {
        resyncIndex = maxPackageIndex;
        StubbornReceiver::setMaxPackageIndex(maxPackageIndex);
    }

    void SetDataToReceive(uint8_t *dataToReceive, uint8_t maxLength)
    {
        buffer = dataToReceive;
        StubbornReceiver::SetDataToReceive(dataToReceive, maxLength);
    }

    void ReceiveData(uint8_t packageIndex, uint8_t const *receiveData, uint8_t dataLen)
    {
        if (packageIndex == lastIndex &&
            (packageIndex == resyncIndex || (packageIndex == 1 && memcmp(buffer, receiveData, dataLen) == 0)))
            return;
        const bool confirm = GetCurrentConfirm();
        StubbornReceiver::ReceiveData(packageIndex, receiveData, dataLen);
        if (GetCurrentConfirm() != confirm)
            lastIndex = packageIndex;
    }

private:
    uint8_t *buffer = nullptr;
    uint8_t resyncIndex = 0;
    uint8_t lastIndex = 0;
};
