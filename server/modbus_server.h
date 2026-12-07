
#ifndef FOKKER_MODBUS_SERVER_H_
#define FOKKER_MODBUS_SERVER_H_

#include "modbus_port_interface.h"
#include "modbus_server_interface.h"

#include "etl/array.h"
#include "etl/byte_stream.h"

template <typename Framer>
class ModbusServer : public ModbusServerInterface
{
  public:
    ModbusServer(ModbusPortInterface& port, uint8_t serverAddress, const DataCallbacks& callbacks)
        : m_callbacks(callbacks), m_serverAddress(serverAddress), m_port(port)
    {
    }

    void Start() override
    {
        m_port.Start();
        Listen();
    }

  private:
    using FunctionCodes = ModbusDefinitions::FunctionCodes;

    static constexpr uint8_t  BROADCAST_ADDRESS           = 0x00;
    static constexpr uint16_t MAX_READ_REGISTERS          = 125;
    static constexpr uint16_t MAX_WRITE_REGISTERS         = 123;
    static constexpr uint16_t EXCEPTION_RESPONSE_PDU_SIZE = 2;
    static constexpr uint32_t REGISTER_ADDRESS_SPACE_SIZE = 0x10000;
    static constexpr uint16_t NO_RESPONSE                 = 0;

    void Listen()
    {
        m_port.Receive(
            m_buffer, 0, ModbusPortInterface::ReceiveCallback::create<ModbusServer, &ModbusServer::HandleReceiveComplete>(*this));
    }

    void HandleReceiveComplete(ModbusPortInterface::PortResult result, uint16_t length)
    {
        uint16_t responsePduSize = NO_RESPONSE;

        if ((result == ModbusPortInterface::PortResult::NO_ERROR) && (length <= m_buffer.size())) {
            responsePduSize = HandleRequest(length);
        } else {
            m_port.Cleanup();
        }

        if (responsePduSize == NO_RESPONSE) {
            Listen();
        } else {
            m_port.Transmit({m_buffer.data(), Framer::ADU_BEGIN_SIZE_BYTES + responsePduSize + Framer::ADU_END_SIZE_BYTES},
                            ModbusPortInterface::TransmitCallback::create<ModbusServer, &ModbusServer::HandleTransmitComplete>(*this));
        }
    }

    void HandleTransmitComplete(ModbusPortInterface::PortResult result)
    {
        if (result != ModbusPortInterface::PortResult::NO_ERROR) {
            m_port.Cleanup();
        }
        Listen();
    }

    // Returns the size of the response PDU, or NO_RESPONSE when nothing has to be sent back
    uint16_t HandleRequest(uint16_t length)
    {
        if (length < Framer::MINIMUM_PDU_SIZE) {
            return NO_RESPONSE;
        }

        const uint8_t  address       = Framer::GetAddress(m_buffer.data());
        const uint16_t transactionId = Framer::GetTransactionId(m_buffer.data());
        const bool     isBroadcast   = (address == BROADCAST_ADDRESS);

        if ((address != m_serverAddress) && !isBroadcast) {
            return NO_RESPONSE; // Not for us
        }

        const uint16_t requestPduSize = Framer::ValidateAduFrame(m_buffer.data(), length, transactionId, address);
        if (requestPduSize == 0) {
            return NO_RESPONSE; // Corrupt frame, the client will time out
        }

        const uint8_t       functionCode = m_buffer[Framer::ADU_BEGIN_SIZE_BYTES];
        const FunctionCodes function     = ModbusDefinitions::ToFunctionCode(functionCode);
        if (isBroadcast && !IsWriteFunction(function)) {
            return NO_RESPONSE; // Only writes can be broadcast
        }

        uint16_t       responsePduSize = 0;
        ExceptionCodes exception       = HandlePdu(Framer::ADU_BEGIN_SIZE_BYTES, requestPduSize, responsePduSize);

        if (isBroadcast) {
            return NO_RESPONSE; // Broadcasts are executed but never answered
        }

        if (exception != ExceptionCodes::DEFAULT_VALUE) {
            m_buffer[Framer::ADU_BEGIN_SIZE_BYTES]     = functionCode | 0x80;
            m_buffer[Framer::ADU_BEGIN_SIZE_BYTES + 1] = static_cast<uint8_t>(exception);
            responsePduSize                            = EXCEPTION_RESPONSE_PDU_SIZE;
        }

        Framer::BuildAduFrame(m_buffer.data(), responsePduSize, transactionId, address);
        return responsePduSize;
    }

    // Parses the request PDU and writes the response PDU in the same place in the buffer
    ExceptionCodes HandlePdu(uint8_t pduOffset, uint16_t requestPduSize, uint16_t& responsePduSize)
    {
        etl::byte_stream_reader reader(m_buffer.data() + pduOffset, requestPduSize, etl::endian::big);
        const FunctionCodes     function = ModbusDefinitions::ToFunctionCode(reader.read_unchecked<uint8_t>());

        switch (function) {
        case FunctionCodes::READ_HOLDING_REGISTERS:
            return HandleReadRegisters(reader, m_callbacks.m_readHoldingRegisters, pduOffset, responsePduSize);
        case FunctionCodes::READ_INPUT_REGISTERS:
            return HandleReadRegisters(reader, m_callbacks.m_readInputRegisters, pduOffset, responsePduSize);
        case FunctionCodes::WRITE_SINGLE_REGISTER:
            return HandleWriteSingleRegister(reader, requestPduSize, responsePduSize);
        case FunctionCodes::WRITE_MULTIPLE_REGISTERS:
            return HandleWriteMultipleRegisters(reader, requestPduSize, responsePduSize);
        default:
            // Coils and discrete inputs are planned for v2
            return ExceptionCodes::ILLEGAL_FUNCTION;
        }
    }

    ExceptionCodes HandleReadRegisters(etl::byte_stream_reader&     reader,
                                       const ReadRegistersCallback& callback,
                                       uint8_t                      pduOffset,
                                       uint16_t&                    responsePduSize)
    {
        static constexpr uint16_t REQUEST_DATA_SIZE = 4; // Address + quantity

        if (!callback.is_valid()) {
            return ExceptionCodes::ILLEGAL_FUNCTION;
        }
        if (reader.available_bytes() != REQUEST_DATA_SIZE) {
            return ExceptionCodes::ILLEGAL_DATA_VALUE;
        }

        const uint16_t registerAddress = reader.read_unchecked<uint16_t>();
        const uint16_t quantity        = reader.read_unchecked<uint16_t>();

        if ((quantity == 0) || (quantity > MAX_READ_REGISTERS)) {
            return ExceptionCodes::ILLEGAL_DATA_VALUE;
        }
        if (!IsInAddressSpace(registerAddress, quantity)) {
            return ExceptionCodes::ILLEGAL_DATA_ADDRESS;
        }

        const ExceptionCodes exception = callback(registerAddress, quantity, m_registers.data());
        if (exception != ExceptionCodes::DEFAULT_VALUE) {
            return exception;
        }

        // Response: function code (kept in place), byte count, register values
        etl::byte_stream_writer writer(m_buffer.data() + pduOffset + 1, m_buffer.end(), etl::endian::big);
        writer.write_unchecked<uint8_t>(static_cast<uint8_t>(quantity * 2));
        writer.write_unchecked(m_registers.data(), quantity);

        responsePduSize = 1 + writer.size_bytes();
        return ExceptionCodes::DEFAULT_VALUE;
    }

    ExceptionCodes HandleWriteSingleRegister(etl::byte_stream_reader& reader, uint16_t requestPduSize, uint16_t& responsePduSize)
    {
        static constexpr uint16_t REQUEST_PDU_SIZE = 5; // Function code + address + value

        if (!m_callbacks.m_writeHoldingRegisters.is_valid()) {
            return ExceptionCodes::ILLEGAL_FUNCTION;
        }
        if (requestPduSize != REQUEST_PDU_SIZE) {
            return ExceptionCodes::ILLEGAL_DATA_VALUE;
        }

        const uint16_t registerAddress = reader.read_unchecked<uint16_t>();
        m_registers[0]                 = reader.read_unchecked<uint16_t>();

        const ExceptionCodes exception = m_callbacks.m_writeHoldingRegisters(registerAddress, 1, m_registers.data());

        // Response is an echo of the request
        responsePduSize = REQUEST_PDU_SIZE;
        return exception;
    }

    ExceptionCodes HandleWriteMultipleRegisters(etl::byte_stream_reader& reader, uint16_t requestPduSize, uint16_t& responsePduSize)
    {
        static constexpr uint16_t REQUEST_HEADER_SIZE = 6; // Function code + address + quantity + byte count
        static constexpr uint16_t RESPONSE_PDU_SIZE   = 5; // Function code + address + quantity

        if (!m_callbacks.m_writeHoldingRegisters.is_valid()) {
            return ExceptionCodes::ILLEGAL_FUNCTION;
        }
        if (requestPduSize < REQUEST_HEADER_SIZE) {
            return ExceptionCodes::ILLEGAL_DATA_VALUE;
        }

        const uint16_t registerAddress = reader.read_unchecked<uint16_t>();
        const uint16_t quantity        = reader.read_unchecked<uint16_t>();
        const uint8_t  byteCount       = reader.read_unchecked<uint8_t>();

        if ((quantity == 0) || (quantity > MAX_WRITE_REGISTERS) || (byteCount != (quantity * 2)) ||
            (reader.available_bytes() != byteCount)) {
            return ExceptionCodes::ILLEGAL_DATA_VALUE;
        }
        if (!IsInAddressSpace(registerAddress, quantity)) {
            return ExceptionCodes::ILLEGAL_DATA_ADDRESS;
        }

        for (uint16_t registerIndex = 0; registerIndex < quantity; ++registerIndex) {
            m_registers[registerIndex] = reader.read_unchecked<uint16_t>();
        }

        const ExceptionCodes exception = m_callbacks.m_writeHoldingRegisters(registerAddress, quantity, m_registers.data());

        // Response: function code, address and quantity, which are still in place from the request
        responsePduSize = RESPONSE_PDU_SIZE;
        return exception;
    }

    static constexpr bool IsWriteFunction(FunctionCodes function)
    {
        return (function == FunctionCodes::WRITE_SINGLE_REGISTER) || (function == FunctionCodes::WRITE_MULTIPLE_REGISTERS) ||
            (function == FunctionCodes::WRITE_SINGLE_COIL) || (function == FunctionCodes::WRITE_MULTIPLE_COILS);
    }

    static constexpr bool IsInAddressSpace(uint16_t registerAddress, uint16_t quantity)
    {
        return (static_cast<uint32_t>(registerAddress) + quantity) <= REGISTER_ADDRESS_SPACE_SIZE;
    }

  private:
    DataCallbacks                             m_callbacks;
    uint8_t                                   m_serverAddress;
    etl::array<uint16_t, MAX_READ_REGISTERS>  m_registers = {};
    etl::array<uint8_t, Framer::MAX_PDU_SIZE> m_buffer    = {};

    ModbusPortInterface& m_port;
};

#endif // FOKKER_MODBUS_SERVER_H_
