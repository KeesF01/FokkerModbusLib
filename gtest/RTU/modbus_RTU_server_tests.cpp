#include "RTU_framer.h"
#include "modbus_port_mock.h"
#include "modbus_server.h"

#include <gtest/gtest.h>
#include <vector>

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

class RtuServerTestFixture : public ::testing::Test
{
  public:
    using ExceptionCodes = ModbusServerInterface::ExceptionCodes;

    static constexpr uint8_t  SERVER_ADDRESS = 0x11;
    static constexpr uint16_t DATA_SIZE      = 0x80;

    NiceMock<ModbusRtuPortMock> m_portMock;

    // Captured port interaction
    ModbusPortInterface::ReceiveCallback  m_rxCallback{};
    ModbusPortInterface::TransmitCallback m_txCallback{};
    etl::span<uint8_t>                    m_rxBuffer{};
    std::vector<uint8_t>                  m_transmitted{};
    int                                   m_receiveCalls  = 0;
    int                                   m_transmitCalls = 0;

    // Fake application data
    uint16_t              m_holdingRegisters[DATA_SIZE] = {};
    uint16_t              m_inputRegisters[DATA_SIZE]   = {};
    int                   m_callbackCalls               = 0;
    uint16_t              m_lastAddress                 = 0;
    uint16_t              m_lastQuantity                = 0;
    std::vector<uint16_t> m_lastWritten{};
    ExceptionCodes        m_callbackResult = ExceptionCodes::DEFAULT_VALUE;

    ModbusServerInterface::DataCallbacks m_callbacks{};

    RtuServerTestFixture()
    {
        ON_CALL(m_portMock, Receive(_, _, _))
            .WillByDefault([this](etl::span<uint8_t> buffer, uint16_t, const ModbusPortInterface::ReceiveCallback& callback) {
                m_rxBuffer   = buffer;
                m_rxCallback = callback;
                ++m_receiveCalls;
                return true;
            });
        ON_CALL(m_portMock, Transmit(_, _))
            .WillByDefault([this](etl::array_view<uint8_t> tx, const ModbusPortInterface::TransmitCallback& callback) {
                m_transmitted.assign(tx.begin(), tx.end());
                m_txCallback = callback;
                ++m_transmitCalls;
                return true;
            });

        for (uint16_t i = 0; i < DATA_SIZE; ++i) {
            m_holdingRegisters[i] = static_cast<uint16_t>(0x1000 + i);
            m_inputRegisters[i]   = static_cast<uint16_t>(0x2000 + i);
        }

        m_callbacks.m_readHoldingRegisters = ModbusServerInterface::ReadRegistersCallback::create<RtuServerTestFixture,
                                                                                                  &RtuServerTestFixture::ReadHolding>(
            *this);
        m_callbacks.m_readInputRegisters    = ModbusServerInterface::ReadRegistersCallback::create<RtuServerTestFixture,
                                                                                                   &RtuServerTestFixture::ReadInput>(*this);
        m_callbacks.m_writeHoldingRegisters = ModbusServerInterface::WriteRegistersCallback::create<RtuServerTestFixture,
                                                                                                    &RtuServerTestFixture::WriteHolding>(
            *this);
    }

    ExceptionCodes Read(const uint16_t* source, uint16_t address, uint16_t quantity, uint16_t* values)
    {
        ++m_callbackCalls;
        m_lastAddress  = address;
        m_lastQuantity = quantity;
        if (m_callbackResult != ExceptionCodes::DEFAULT_VALUE) {
            return m_callbackResult;
        }
        if ((address + quantity) > DATA_SIZE) {
            return ExceptionCodes::ILLEGAL_DATA_ADDRESS;
        }
        std::copy(source + address, source + address + quantity, values);
        return ExceptionCodes::DEFAULT_VALUE;
    }
    ExceptionCodes ReadHolding(uint16_t address, uint16_t quantity, uint16_t* values)
    {
        return Read(m_holdingRegisters, address, quantity, values);
    }
    ExceptionCodes ReadInput(uint16_t address, uint16_t quantity, uint16_t* values)
    {
        return Read(m_inputRegisters, address, quantity, values);
    }
    ExceptionCodes WriteHolding(uint16_t address, uint16_t quantity, const uint16_t* values)
    {
        ++m_callbackCalls;
        m_lastAddress  = address;
        m_lastQuantity = quantity;
        m_lastWritten.assign(values, values + quantity);
        if (m_callbackResult != ExceptionCodes::DEFAULT_VALUE) {
            return m_callbackResult;
        }
        if ((address + quantity) > DATA_SIZE) {
            return ExceptionCodes::ILLEGAL_DATA_ADDRESS;
        }
        std::copy(values, values + quantity, m_holdingRegisters + address);
        return ExceptionCodes::DEFAULT_VALUE;
    }

    static std::vector<uint8_t> WithCrc(std::vector<uint8_t> frame)
    {
        const uint16_t crc = RTUFramer::CalcCRC16(frame.data(), frame.size());
        frame.push_back(ModbusDefinitions::LSB(crc));
        frame.push_back(ModbusDefinitions::MSB(crc));
        return frame;
    }

    void ReceiveFrame(const std::vector<uint8_t>& frame, ModbusPortInterface::PortResult result = ModbusPortInterface::PortResult::NO_ERROR)
    {
        ASSERT_TRUE(static_cast<bool>(m_rxCallback));
        ASSERT_GE(m_rxBuffer.size(), frame.size());
        std::copy(frame.begin(), frame.end(), m_rxBuffer.begin());
        m_rxCallback(result, static_cast<uint16_t>(frame.size()));
    }

    void ExpectNoResponseAndListening(int expectedReceiveCalls = 2)
    {
        EXPECT_EQ(m_transmitCalls, 0);
        EXPECT_EQ(m_receiveCalls, expectedReceiveCalls);
    }
};

class RtuServerStartedFixture : public RtuServerTestFixture
{
  public:
    ModbusServer<RTUFramer> m_server{m_portMock, SERVER_ADDRESS, m_callbacks};

    RtuServerStartedFixture()
    {
        m_server.Start();
    }
};

TEST_F(RtuServerTestFixture, Start_starts_port_and_listens)
{
    ModbusServer<RTUFramer> server{m_portMock, SERVER_ADDRESS, m_callbacks};
    EXPECT_CALL(m_portMock, Start());

    server.Start();

    EXPECT_EQ(m_receiveCalls, 1);
    EXPECT_EQ(m_transmitCalls, 0);
}

// Happy flows
TEST_F(RtuServerStartedFixture, ReadHoldingRegisters_responds_with_values)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x10, 0x00, 0x02}));

    EXPECT_EQ(m_lastAddress, 0x0010);
    EXPECT_EQ(m_lastQuantity, 2);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x03, 0x04, 0x10, 0x10, 0x10, 0x11}));
}

TEST_F(RtuServerStartedFixture, ReadHoldingRegisters_spec_example)
{
    // Example from the Modbus over serial line spec: read 3 registers from address 107 of server 0x11
    m_holdingRegisters[0x6B] = 0xAE41;
    m_holdingRegisters[0x6C] = 0x5652;
    m_holdingRegisters[0x6D] = 0x4340;

    ReceiveFrame({0x11, 0x03, 0x00, 0x6B, 0x00, 0x03, 0x76, 0x87});

    const std::vector<uint8_t> expected = {0x11, 0x03, 0x06, 0xAE, 0x41, 0x56, 0x52, 0x43, 0x40, 0x49, 0xAD};
    EXPECT_EQ(m_transmitted, expected);
}

TEST_F(RtuServerStartedFixture, ReadInputRegisters_responds_with_values)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x04, 0x00, 0x01, 0x00, 0x01}));

    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x04, 0x02, 0x20, 0x01}));
}

TEST_F(RtuServerStartedFixture, WriteSingleRegister_writes_and_echoes)
{
    const std::vector<uint8_t> request = WithCrc({SERVER_ADDRESS, 0x06, 0x00, 0x05, 0xAB, 0xCD});
    ReceiveFrame(request);

    EXPECT_EQ(m_holdingRegisters[5], 0xABCD);
    EXPECT_EQ(m_lastQuantity, 1);
    EXPECT_EQ(m_transmitted, request);
}

TEST_F(RtuServerStartedFixture, WriteMultipleRegisters_writes_and_confirms)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x10, 0x00, 0x08, 0x00, 0x02, 0x04, 0x00, 0x0A, 0x01, 0x02}));

    EXPECT_EQ(m_holdingRegisters[8], 0x000A);
    EXPECT_EQ(m_holdingRegisters[9], 0x0102);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x10, 0x00, 0x08, 0x00, 0x02}));
}

TEST_F(RtuServerStartedFixture, Listens_again_after_transmit)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00, 0x01}));
    ASSERT_EQ(m_transmitCalls, 1);
    EXPECT_EQ(m_receiveCalls, 1);

    m_txCallback(ModbusPortInterface::PortResult::NO_ERROR);

    EXPECT_EQ(m_receiveCalls, 2);
}

TEST_F(RtuServerStartedFixture, Handles_consecutive_requests)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00, 0x01}));
    m_txCallback(ModbusPortInterface::PortResult::NO_ERROR);
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x04, 0x00, 0x02, 0x00, 0x01}));

    EXPECT_EQ(m_transmitCalls, 2);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x04, 0x02, 0x20, 0x02}));
}

// Frames that must be ignored
TEST_F(RtuServerStartedFixture, Ignores_other_server_address)
{
    ReceiveFrame(WithCrc({0x12, 0x03, 0x00, 0x00, 0x00, 0x01}));

    EXPECT_EQ(m_callbackCalls, 0);
    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Ignores_invalid_crc)
{
    std::vector<uint8_t> frame = WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00, 0x01});
    frame.back() ^= 0xFF;
    ReceiveFrame(frame);

    EXPECT_EQ(m_callbackCalls, 0);
    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Ignores_too_short_frame)
{
    ReceiveFrame({SERVER_ADDRESS, 0x03});

    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Receive_error_cleans_up_and_listens_again)
{
    EXPECT_CALL(m_portMock, Cleanup());

    ReceiveFrame({}, ModbusPortInterface::PortResult::TIMEOUT_ERROR);

    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Transmit_error_cleans_up_and_listens_again)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00, 0x01}));
    EXPECT_CALL(m_portMock, Cleanup());

    m_txCallback(ModbusPortInterface::PortResult::BUSY_ERROR);

    EXPECT_EQ(m_receiveCalls, 2);
}

// Broadcast
TEST_F(RtuServerStartedFixture, Broadcast_write_is_executed_without_response)
{
    ReceiveFrame(WithCrc({0x00, 0x06, 0x00, 0x03, 0x12, 0x34}));

    EXPECT_EQ(m_holdingRegisters[3], 0x1234);
    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Broadcast_read_is_ignored)
{
    ReceiveFrame(WithCrc({0x00, 0x03, 0x00, 0x00, 0x00, 0x01}));

    EXPECT_EQ(m_callbackCalls, 0);
    ExpectNoResponseAndListening();
}

TEST_F(RtuServerStartedFixture, Broadcast_write_error_is_not_answered)
{
    ReceiveFrame(WithCrc({0x00, 0x06, 0x00, 0x90, 0x12, 0x34}));

    EXPECT_EQ(m_callbackCalls, 1);
    ExpectNoResponseAndListening();
}

// Exception responses
TEST_F(RtuServerStartedFixture, Unsupported_function_returns_illegal_function)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x01, 0x00, 0x00, 0x00, 0x08})); // Read coils, planned for v2

    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x81, 0x01}));
}

TEST_F(RtuServerTestFixture, Missing_callback_returns_illegal_function)
{
    ModbusServerInterface::DataCallbacks onlyHolding{};
    onlyHolding.m_readHoldingRegisters = m_callbacks.m_readHoldingRegisters;
    ModbusServer<RTUFramer> server{m_portMock, SERVER_ADDRESS, onlyHolding};
    server.Start();

    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x04, 0x00, 0x00, 0x00, 0x01}));
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x84, 0x01}));

    m_txCallback(ModbusPortInterface::PortResult::NO_ERROR);
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x06, 0x00, 0x00, 0x00, 0x01}));
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x86, 0x01}));
}

TEST_F(RtuServerStartedFixture, Callback_exception_is_returned)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x7F, 0x00, 0x02})); // Beyond the fake data

    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x83, 0x02}));
}

TEST_F(RtuServerStartedFixture, Callback_device_failure_is_returned_for_write)
{
    m_callbackResult = ExceptionCodes::SERVER_DEVICE_FAILURE;

    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x10, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x01}));

    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x90, 0x04}));
}

TEST_F(RtuServerStartedFixture, Read_quantity_zero_returns_illegal_data_value)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00, 0x00}));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x83, 0x03}));
}

TEST_F(RtuServerStartedFixture, Read_quantity_above_125_returns_illegal_data_value)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x04, 0x00, 0x00, 0x00, 0x7E}));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x84, 0x03}));
}

TEST_F(RtuServerStartedFixture, Read_beyond_address_space_returns_illegal_data_address)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0xFF, 0xFF, 0x00, 0x02}));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x83, 0x02}));
}

TEST_F(RtuServerStartedFixture, Read_with_wrong_length_returns_illegal_data_value)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x03, 0x00, 0x00, 0x00}));

    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x83, 0x03}));
}

TEST_F(RtuServerStartedFixture, WriteMultiple_byte_count_mismatch_returns_illegal_data_value)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x10, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x01}));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x90, 0x03}));
}

TEST_F(RtuServerStartedFixture, WriteMultiple_quantity_above_123_returns_illegal_data_value)
{
    // 124 registers do not fit in an RTU frame, so only the header is checked here
    const std::vector<uint8_t> frame = {SERVER_ADDRESS, 0x10, 0x00, 0x00, 0x00, 0x7C, 0xF8, 0x00, 0x01};
    ReceiveFrame(WithCrc(frame));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x90, 0x03}));
}

TEST_F(RtuServerStartedFixture, WriteSingle_with_wrong_length_returns_illegal_data_value)
{
    ReceiveFrame(WithCrc({SERVER_ADDRESS, 0x06, 0x00, 0x00, 0x00, 0x01, 0x00}));

    EXPECT_EQ(m_callbackCalls, 0);
    EXPECT_EQ(m_transmitted, WithCrc({SERVER_ADDRESS, 0x86, 0x03}));
}
