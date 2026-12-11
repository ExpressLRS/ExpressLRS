#include <cstring>

#include "unity.h"

#include "CRSFRouter.h"
#include "crsf_protocol.h" // For CRSF types and constants

// --- Mock CRSFConnector ---
class MockConnector final : public CRSFConnector
{
public:
    crsf_addr_e forwardedToAddr = CRSF_ADDRESS_BROADCAST; // Address it claims to forward to
    bool forwardMessageCalled = false;
    crsf_ext_header_t lastForwardedMessage{};
    uint8_t lastFrame[CRSF_MAX_PACKET_LEN]{};

    explicit MockConnector(crsf_addr_e forwardsTo = CRSF_ADDRESS_BROADCAST)
        : forwardedToAddr(forwardsTo)
    {
        addDevice(forwardsTo);
    }

    // Implement pure virtual or necessary methods for testing
    void forwardMessage(const crsf_header_t *message) override
    {
        forwardMessageCalled = true;
        if (message)
        {
            if (message->type < CRSF_FRAMETYPE_DEVICE_PING)
                memcpy(&lastForwardedMessage, message, sizeof(crsf_header_t));
            else
                memcpy(&lastForwardedMessage, message, sizeof(crsf_ext_header_t));
            // Other tests pass bare headers whose frame_size exceeds the object
            if (message->type == CRSF_FRAMETYPE_PARAMETER_SETTINGS_ENTRY)
                memcpy(lastFrame, message, message->frame_size + CRSF_FRAME_NOT_COUNTED_BYTES);
        }
    }

    void reset()
    {
        forwardMessageCalled = false;
        memset(&lastForwardedMessage, 0, sizeof(lastForwardedMessage));
    }
};

// --- Mock CRSFEndpoint Derived Class ---
class MockEndpoint final : public CRSFEndpoint
{
public:
    bool handleMessageResult = false; // Controllable result for handleMessage
    bool handleMessageCalled = false;
    crsf_ext_header_t lastHandledMessage{};

    // Call base constructor
    explicit MockEndpoint(crsf_addr_e device_id = CRSF_ADDRESS_FLIGHT_CONTROLLER)
        : CRSFEndpoint(device_id) {}

    // Implement the pure virtual function
    void handleMessage(const crsf_header_t *message) override
    {
        handleMessageCalled = true;
        if (message)
        {
            if (message->type < CRSF_FRAMETYPE_DEVICE_PING)
                memcpy(&lastHandledMessage, message, sizeof(crsf_header_t));
            else
                memcpy(&lastHandledMessage, message, sizeof(crsf_ext_header_t));
        }
    }

    using CRSFEndpoint::registerParameter;
    using CRSFEndpoint::parameterUpdateReq;
    using CRSFEndpoint::setTextSelectionValue;
    using CRSFEndpoint::setUint8Value;
    using CRSFEndpoint::setInt8Value;
    using CRSFEndpoint::setUint16Value;
    using CRSFEndpoint::setInt16Value;

    void reset()
    {
        handleMessageCalled = false;
        handleMessageResult = false;
        memset(&lastHandledMessage, 0, sizeof(lastHandledMessage));
    }
};

// --- Test Globals ---
CRSFRouter crsfRouter;
static CRSFRouter *router;
static MockEndpoint *testEndpoint = nullptr;
static MockConnector *connector1 = nullptr;
static MockConnector *connector2 = nullptr;
static MockConnector *connector3 = nullptr;

// --- Helper to create a message ---
// Creates an extended frame for simplicity in tests involving destination addresses
void create_test_message(crsf_ext_header_t *msg, crsf_frame_type_e type, crsf_addr_e dest, crsf_addr_e origin)
{
    memset(msg, 0, sizeof(crsf_ext_header_t)); // Start clean
    msg->device_addr = dest;
    msg->frame_size = 4; // Size includes type, ext dest, ext src
    msg->type = type;
    msg->dest_addr = dest;
    msg->orig_addr = origin;
}

void create_simple_test_message(crsf_header_t *msg, crsf_frame_type_e type, crsf_addr_e dest_device_addr)
{
    memset(msg, 0, sizeof(crsf_header_t)); // Start clean
    msg->sync_byte = dest_device_addr;
    msg->frame_size = 2; // Size includes type
    msg->type = type;
}

// --- Unity Setup and Teardown ---
void setUp()
{
    router = new CRSFRouter();
    testEndpoint = new MockEndpoint(CRSF_ADDRESS_FLIGHT_CONTROLLER);
    connector1 = new MockConnector(CRSF_ADDRESS_RADIO_TRANSMITTER);   // Knows about forwarding messages for CRSF_ADDRESS_RADIO_TRANSMITTER
    connector2 = new MockConnector(CRSF_ADDRESS_CRSF_RECEIVER); // Knows about forwarding messages for CRSF_ADDRESS_CRSF_RECEIVER
    connector3 = new MockConnector();                    // Doesn't specifically forward any address

    router->addEndpoint(testEndpoint);
    router->addConnector(connector1);
    router->addConnector(connector2);
    router->addConnector(connector3);

    testEndpoint->reset();
    connector1->reset();
    connector2->reset();
    connector3->reset();
}

void tearDown()
{
    delete router;
    router = nullptr;
    delete testEndpoint;
    delete connector1;
    delete connector2;
    delete connector3;
    testEndpoint = nullptr;
    connector1 = nullptr;
    connector2 = nullptr;
    connector3 = nullptr;
}

// --- Test Cases for CRSFEndpoint ---

void test_ProcessMessage_AddressedToEndpoint_Handled()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_FLIGHT_CONTROLLER, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(nullptr, (crsf_header_t *)&msg);

    TEST_ASSERT_TRUE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_FLIGHT_CONTROLLER, testEndpoint->lastHandledMessage.dest_addr);
    TEST_ASSERT_FALSE(connector1->forwardMessageCalled);
    TEST_ASSERT_FALSE(connector2->forwardMessageCalled);
    TEST_ASSERT_FALSE(connector3->forwardMessageCalled);
}

void test_ProcessMessage_NotAddressedToEndpoint_NotHandled()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_CRSF_TRANSMITTER, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(nullptr, (crsf_header_t *)&msg);

    TEST_ASSERT_FALSE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_CRSF_TRANSMITTER, connector1->lastForwardedMessage.dest_addr);
    TEST_ASSERT_TRUE(connector2->forwardMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_CRSF_TRANSMITTER, connector2->lastForwardedMessage.dest_addr);
    TEST_ASSERT_TRUE(connector3->forwardMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_CRSF_TRANSMITTER, connector3->lastForwardedMessage.dest_addr);
}

void test_ProcessMessage_AddressedToOther_KnownConnector()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_RADIO_TRANSMITTER, CRSF_ADDRESS_CRSF_RECEIVER);

    router->processMessage(nullptr, (crsf_header_t *)&msg);

    TEST_ASSERT_FALSE(testEndpoint->handleMessageCalled); // Not addressed here
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);   // Should be forwarded to connector1
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_RADIO_TRANSMITTER, connector1->lastForwardedMessage.dest_addr);
    TEST_ASSERT_FALSE(connector2->forwardMessageCalled);
    TEST_ASSERT_FALSE(connector3->forwardMessageCalled);
}

void test_ProcessMessage_AddressedToOther_KnownConnector_FromConnector1()
{
    crsf_ext_header_t msg;
    // Message for CRSF_ADDRESS_CRSF_RECEIVER (handled by connector2), coming *from* connector1
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_CRSF_RECEIVER, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(connector1, (crsf_header_t *)&msg); // Source connector is connector1

    TEST_ASSERT_FALSE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_FALSE(connector1->forwardMessageCalled); // Not forwarded back to source
    TEST_ASSERT_TRUE(connector2->forwardMessageCalled);  // Should be forwarded to connector2
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_CRSF_RECEIVER, connector2->lastForwardedMessage.dest_addr);
    TEST_ASSERT_FALSE(connector3->forwardMessageCalled);
}

void test_ProcessMessage_AddressedToOther_UnknownConnector()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_ELRS_LUA, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(nullptr, (crsf_header_t *)&msg);

    TEST_ASSERT_FALSE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled); // Broadcast because destination unknown
    TEST_ASSERT_TRUE(connector2->forwardMessageCalled); // Broadcast
    TEST_ASSERT_TRUE(connector3->forwardMessageCalled); // Broadcast
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_ELRS_LUA, connector1->lastForwardedMessage.dest_addr);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_ELRS_LUA, connector2->lastForwardedMessage.dest_addr);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_ELRS_LUA, connector3->lastForwardedMessage.dest_addr);
}

void test_ProcessMessage_Broadcast_FromNull()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_BROADCAST, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(nullptr, (crsf_header_t *)&msg);

    TEST_ASSERT_TRUE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);
    TEST_ASSERT_TRUE(connector2->forwardMessageCalled);
    TEST_ASSERT_TRUE(connector3->forwardMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_BROADCAST, connector1->lastForwardedMessage.dest_addr);
}

void test_ProcessMessage_Broadcast_FromConnector2()
{
    crsf_ext_header_t msg;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_BROADCAST, CRSF_ADDRESS_CRSF_RECEIVER);

    router->processMessage(connector2, (crsf_header_t *)&msg); // Source connector is connector2

    TEST_ASSERT_TRUE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);
    TEST_ASSERT_FALSE(connector2->forwardMessageCalled);
    TEST_ASSERT_TRUE(connector3->forwardMessageCalled);
}

void test_ProcessMessage_ExtendedFrameFromConnector_CallsAddDevice()
{
    crsf_ext_header_t msg;
    constexpr crsf_addr_e origin_addr = CRSF_ADDRESS_ELRS_LUA;
    create_test_message(&msg, CRSF_FRAMETYPE_DEVICE_PING, CRSF_ADDRESS_FLIGHT_CONTROLLER, origin_addr);

    TEST_ASSERT_FALSE(connector1->forwardsTo(origin_addr));

    router->processMessage(connector1, (crsf_header_t *)&msg);

    TEST_ASSERT_TRUE(connector1->forwardsTo(origin_addr));
    TEST_ASSERT_FALSE(connector2->forwardsTo(origin_addr));
    TEST_ASSERT_FALSE(connector3->forwardsTo(origin_addr));
}

void test_ProcessMessage_SimpleFrame_AddressedToOther_KnownConnector()
{
    crsf_header_t msg;
    create_simple_test_message(&msg, CRSF_FRAMETYPE_VARIO, CRSF_ADDRESS_RADIO_TRANSMITTER);

    router->processMessage(nullptr, &msg);

    TEST_ASSERT_TRUE(testEndpoint->handleMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_RADIO_TRANSMITTER, testEndpoint->lastHandledMessage.device_addr);
    TEST_ASSERT_FALSE(testEndpoint->handleMessageResult);

    // Now check forwarding
    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);
    // Check the forwarded message still looks like the original legacy message
    TEST_ASSERT_EQUAL_UINT8(CRSF_ADDRESS_RADIO_TRANSMITTER, connector1->lastForwardedMessage.device_addr);
    TEST_ASSERT_EQUAL_UINT8(CRSF_FRAMETYPE_VARIO, connector1->lastForwardedMessage.type);
    // Simple messages should be forwarded to all connectors
    TEST_ASSERT_TRUE(connector2->forwardMessageCalled);
    TEST_ASSERT_TRUE(connector3->forwardMessageCalled);
}

// --- Test Cases for parameters ---

static int8Parameter testUint8Param = {
    {"U8", CRSF_UINT8},
    {{5, 1, 16}},
    "ch"
};
static int8Parameter testInt8Param = {
    {"I8", CRSF_INT8},
    {{0, (uint8_t)-10, 10}},
    "dB"
};
static int16Parameter testUint16Param = {
    {"U16", CRSF_UINT16},
    {{0, htobe16(476), htobe16(2523)}},
    "us"
};
// the full uint16 range, so a write can have its top bit set
static int16Parameter testWideUint16Param = {
    {"U16W", CRSF_UINT16},
    {{0, 0, htobe16(65535)}},
    ""
};
static int16Parameter testInt16Param = {
    {"I16", CRSF_INT16},
    {{0, htobe16((uint16_t)-500), htobe16(500)}},
    "m"
};
static selectionParameter testSelectionParam = {
    {"Sel", CRSF_TEXT_SELECTION},
    1,
    "A;B;C",
    "Hz"
};
static stringParameter testInfoParam = {
    {"Info", CRSF_INFO},
    "abc"
};
static commandParameter testCommandParam = {
    {"Cmd", CRSF_COMMAND},
    lcsIdle,
    ""
};
static folderParameter testFolderParam = {
    {"Folder", CRSF_FOLDER},
    nullptr
};

static int32_t lastWrittenValue;
static int writeCount;

static void registerTestParam(propertiesCommon *param, crsf_value_type_e type, uint8_t parent = 0)
{
    param->type = type; // clears a hidden flag left by an earlier test
    lastWrittenValue = 0;
    writeCount = 0;
    testEndpoint->registerParameter(param, [](propertiesCommon *item, int32_t arg) {
        lastWrittenValue = arg;
        writeCount++;
    }, parent);
}

static void hide(propertiesCommon *param)
{
    param->type = (crsf_value_type_e)(param->type | CRSF_FIELD_HIDDEN);
}

static int32_t writeParam(const propertiesCommon *param, std::initializer_list<uint8_t> bytes)
{
    uint8_t payload[4] = {};
    memcpy(payload, bytes.begin(), bytes.size());
    testEndpoint->parameterUpdateReq(CRSF_ADDRESS_RADIO_TRANSMITTER, CRSF_FRAMETYPE_PARAMETER_WRITE, param->id, payload);
    TEST_ASSERT_EQUAL_INT(1, writeCount);
    return lastWrittenValue;
}

// Returns the settings entry payload starting at FieldId:
// FieldId, ChunksRemain, Parent, Type, Name\0, type-specific data
static const uint8_t *readParam(const propertiesCommon *param)
{
    // Parameter replies go out through the global router
    crsfRouter.addConnector(connector1);
    uint8_t chunk = 0;
    testEndpoint->parameterUpdateReq(CRSF_ADDRESS_RADIO_TRANSMITTER, CRSF_FRAMETYPE_PARAMETER_READ, param->id, &chunk);
    crsfRouter.removeConnector(connector1);

    TEST_ASSERT_TRUE(connector1->forwardMessageCalled);
    TEST_ASSERT_EQUAL_UINT8(CRSF_FRAMETYPE_PARAMETER_SETTINGS_ENTRY, connector1->lastFrame[2]);
    const uint8_t *entry = &connector1->lastFrame[sizeof(crsf_ext_header_t)];
    TEST_ASSERT_EQUAL_UINT8(param->id, entry[0]);
    TEST_ASSERT_EQUAL_UINT8(0, entry[1]);
    TEST_ASSERT_EQUAL_UINT8(param->parent, entry[2]);
    TEST_ASSERT_EQUAL_STRING(param->name, (const char *)&entry[4]);
    return entry;
}

static const uint8_t *entryData(const propertiesCommon *param, const uint8_t *entry)
{
    return entry + 4 + strlen(param->name) + 1;
}

#define ASSERT_ENTRY_DATA(param, entry, ...)                                                       \
    {                                                                                              \
        const uint8_t expected[] = {__VA_ARGS__};                                                  \
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, entryData(&(param).common, entry), sizeof(expected)); \
    }

void test_Parameter_Read_Uint8()
{
    registerTestParam(&testUint8Param.common, CRSF_UINT8);
    MockEndpoint::setUint8Value(&testUint8Param, 12);

    const uint8_t *entry = readParam(&testUint8Param.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_UINT8, entry[3]);
    // value, min, max, default, units
    ASSERT_ENTRY_DATA(testUint8Param, entry, 12, 1, 16, 0, 'c', 'h', 0);
}

void test_Parameter_Read_Int8()
{
    registerTestParam(&testInt8Param.common, CRSF_INT8);
    MockEndpoint::setInt8Value(&testInt8Param, -3);

    const uint8_t *entry = readParam(&testInt8Param.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_INT8, entry[3]);
    ASSERT_ENTRY_DATA(testInt8Param, entry, 0xFD, 0xF6, 10, 0, 'd', 'B', 0);
}

void test_Parameter_Read_Uint16_IsBigEndian()
{
    registerTestParam(&testUint16Param.common, CRSF_UINT16);
    MockEndpoint::setUint16Value(&testUint16Param, 1500);

    const uint8_t *entry = readParam(&testUint16Param.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_UINT16, entry[3]);
    ASSERT_ENTRY_DATA(testUint16Param, entry,
        0x05, 0xDC, // value 1500
        0x01, 0xDC, // min 476
        0x09, 0xDB, // max 2523
        0x00, 0x00, // default
        'u', 's', 0);
}

void test_Parameter_Read_Int16_IsBigEndian()
{
    registerTestParam(&testInt16Param.common, CRSF_INT16);
    MockEndpoint::setInt16Value(&testInt16Param, -200);

    const uint8_t *entry = readParam(&testInt16Param.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_INT16, entry[3]);
    ASSERT_ENTRY_DATA(testInt16Param, entry,
        0xFF, 0x38, // value -200
        0xFE, 0x0C, // min -500
        0x01, 0xF4, // max 500
        0x00, 0x00, // default
        'm', 0);
}

void test_Parameter_Read_TextSelection()
{
    registerTestParam(&testSelectionParam.common, CRSF_TEXT_SELECTION);
    MockEndpoint::setTextSelectionValue(&testSelectionParam, 2);

    const uint8_t *entry = readParam(&testSelectionParam.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_TEXT_SELECTION, entry[3]);
    // options, value, min, max (last option index), default, units
    ASSERT_ENTRY_DATA(testSelectionParam, entry, 'A', ';', 'B', ';', 'C', 0, 2, 0, 2, 0, 'H', 'z', 0);
}

void test_Parameter_Read_Info()
{
    registerTestParam(&testInfoParam.common, CRSF_INFO);

    const uint8_t *entry = readParam(&testInfoParam.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_INFO, entry[3]);
    ASSERT_ENTRY_DATA(testInfoParam, entry, 'a', 'b', 'c', 0);
}

void test_Parameter_Read_Command()
{
    registerTestParam(&testCommandParam.common, CRSF_COMMAND);

    const uint8_t *entry = readParam(&testCommandParam.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_COMMAND, entry[3]);
    // step, timeout in 10ms, info
    ASSERT_ENTRY_DATA(testCommandParam, entry, lcsIdle, 200, 0);
}

void test_Parameter_Read_FolderListsItsChildren()
{
    registerTestParam(&testUint8Param.common, CRSF_UINT8);
    registerTestParam(&testFolderParam.common, CRSF_FOLDER);
    registerTestParam(&testSelectionParam.common, CRSF_TEXT_SELECTION, testFolderParam.common.id);
    registerTestParam(&testUint16Param.common, CRSF_UINT16, testFolderParam.common.id);

    const uint8_t *entry = readParam(&testFolderParam.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_FOLDER, entry[3]);
    ASSERT_ENTRY_DATA(testFolderParam, entry, testSelectionParam.common.id, testUint16Param.common.id, 0xFF);
    TEST_ASSERT_EQUAL_UINT8(testFolderParam.common.id, readParam(&testUint16Param.common)[2]);
}

void test_Parameter_Read_HiddenSetsFlagAndKeepsLayout()
{
    registerTestParam(&testUint16Param.common, CRSF_UINT16);
    MockEndpoint::setUint16Value(&testUint16Param, 1500);
    hide(&testUint16Param.common);

    const uint8_t *entry = readParam(&testUint16Param.common);

    TEST_ASSERT_EQUAL_UINT8(CRSF_UINT16 | CRSF_FIELD_HIDDEN, entry[3]);
    ASSERT_ENTRY_DATA(testUint16Param, entry, 0x05, 0xDC, 0x01, 0xDC, 0x09, 0xDB, 0x00, 0x00, 'u', 's', 0);
}

void test_Parameter_Write_Uint8()
{
    registerTestParam(&testUint8Param.common, CRSF_UINT8);
    TEST_ASSERT_EQUAL_INT32(16, writeParam(&testUint8Param.common, {16}));
}

void test_Parameter_Write_Int8_IsSigned()
{
    registerTestParam(&testInt8Param.common, CRSF_INT8);
    TEST_ASSERT_EQUAL_INT32(-5, writeParam(&testInt8Param.common, {0xFB}));
}

void test_Parameter_Write_Uint16_DecodesTwoBytes()
{
    registerTestParam(&testUint16Param.common, CRSF_UINT16);
    TEST_ASSERT_EQUAL_INT32(2523, writeParam(&testUint16Param.common, {0x09, 0xDB}));
}

void test_Parameter_Write_Uint16_HighBitIsNotSign()
{
    registerTestParam(&testWideUint16Param.common, CRSF_UINT16);
    TEST_ASSERT_EQUAL_INT32(65336, writeParam(&testWideUint16Param.common, {0xFF, 0x38}));
}

void test_Parameter_Write_Int16_IsSigned()
{
    registerTestParam(&testInt16Param.common, CRSF_INT16);
    TEST_ASSERT_EQUAL_INT32(-200, writeParam(&testInt16Param.common, {0xFF, 0x38}));
}

void test_Parameter_Write_TextSelection()
{
    registerTestParam(&testSelectionParam.common, CRSF_TEXT_SELECTION);
    TEST_ASSERT_EQUAL_INT32(2, writeParam(&testSelectionParam.common, {2}));
}

void test_Parameter_Write_Command()
{
    registerTestParam(&testCommandParam.common, CRSF_COMMAND);
    TEST_ASSERT_EQUAL_INT32(lcsClick, writeParam(&testCommandParam.common, {lcsClick}));
}

void test_Parameter_Write_Hidden_DecodesLikeVisible()
{
    registerTestParam(&testUint8Param.common, CRSF_UINT8);
    hide(&testUint8Param.common);
    TEST_ASSERT_EQUAL_INT32(12, writeParam(&testUint8Param.common, {12}));

    registerTestParam(&testInt8Param.common, CRSF_INT8);
    hide(&testInt8Param.common);
    TEST_ASSERT_EQUAL_INT32(-5, writeParam(&testInt8Param.common, {0xFB}));

    registerTestParam(&testUint16Param.common, CRSF_UINT16);
    hide(&testUint16Param.common);
    TEST_ASSERT_EQUAL_INT32(1500, writeParam(&testUint16Param.common, {0x05, 0xDC}));

    registerTestParam(&testInt16Param.common, CRSF_INT16);
    hide(&testInt16Param.common);
    TEST_ASSERT_EQUAL_INT32(-200, writeParam(&testInt16Param.common, {0xFF, 0x38}));

    registerTestParam(&testSelectionParam.common, CRSF_TEXT_SELECTION);
    hide(&testSelectionParam.common);
    TEST_ASSERT_EQUAL_INT32(2, writeParam(&testSelectionParam.common, {2}));
}

void test_Parameter_Write_WithoutCallbackIsIgnored()
{
    registerTestParam(&testUint8Param.common, CRSF_UINT8);
    testEndpoint->registerParameter(&testInfoParam);

    uint8_t payload[] = {1};
    testEndpoint->parameterUpdateReq(CRSF_ADDRESS_RADIO_TRANSMITTER, CRSF_FRAMETYPE_PARAMETER_WRITE, testInfoParam.common.id, payload);

    TEST_ASSERT_EQUAL_INT(0, writeCount);
}

// --- Test Runner ---
int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_ProcessMessage_AddressedToEndpoint_Handled);
    RUN_TEST(test_ProcessMessage_NotAddressedToEndpoint_NotHandled);
    RUN_TEST(test_ProcessMessage_AddressedToOther_KnownConnector);
    RUN_TEST(test_ProcessMessage_AddressedToOther_KnownConnector_FromConnector1);
    RUN_TEST(test_ProcessMessage_AddressedToOther_UnknownConnector);
    RUN_TEST(test_ProcessMessage_Broadcast_FromNull);
    RUN_TEST(test_ProcessMessage_Broadcast_FromConnector2);
    RUN_TEST(test_ProcessMessage_ExtendedFrameFromConnector_CallsAddDevice);
    RUN_TEST(test_ProcessMessage_SimpleFrame_AddressedToOther_KnownConnector);
    RUN_TEST(test_Parameter_Read_Uint8);
    RUN_TEST(test_Parameter_Read_Int8);
    RUN_TEST(test_Parameter_Read_Uint16_IsBigEndian);
    RUN_TEST(test_Parameter_Read_Int16_IsBigEndian);
    RUN_TEST(test_Parameter_Read_TextSelection);
    RUN_TEST(test_Parameter_Read_Info);
    RUN_TEST(test_Parameter_Read_Command);
    RUN_TEST(test_Parameter_Read_FolderListsItsChildren);
    RUN_TEST(test_Parameter_Read_HiddenSetsFlagAndKeepsLayout);
    RUN_TEST(test_Parameter_Write_Uint8);
    RUN_TEST(test_Parameter_Write_Int8_IsSigned);
    RUN_TEST(test_Parameter_Write_Uint16_DecodesTwoBytes);
    RUN_TEST(test_Parameter_Write_Uint16_HighBitIsNotSign);
    RUN_TEST(test_Parameter_Write_Int16_IsSigned);
    RUN_TEST(test_Parameter_Write_TextSelection);
    RUN_TEST(test_Parameter_Write_Command);
    RUN_TEST(test_Parameter_Write_Hidden_DecodesLikeVisible);
    RUN_TEST(test_Parameter_Write_WithoutCallbackIsIgnored);
    return UNITY_END();
}
