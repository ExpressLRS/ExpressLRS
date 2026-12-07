#ifndef RX_ENDPOINT_H
#define RX_ENDPOINT_H
#include "RxTxEndpoint.h"

class RXEndpoint final : public RxTxEndpoint {
public:
    RXEndpoint();
    bool handleRaw(const CRSFConnector *connector, const crsf_header_t *message) override;
    void handleMessage(const crsf_header_t *message) override;

    void registerParameters() override;
    void updateParameters() override;

private:
    void loadMappingChannelFields();
    void luaparamMappingChannelOut(propertiesCommon *item, uint8_t arg);
    void luaparamSetFailsafe(propertiesCommon *item, uint8_t arg);
};

#endif //RX_ENDPOINT_H
