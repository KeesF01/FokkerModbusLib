
#ifndef FOKKER_MODBUS_SERVER_INTERFACE_H_
#define FOKKER_MODBUS_SERVER_INTERFACE_H_

#include "etl/delegate.h"
#include "general_modbus_definitions.h"

class ModbusServerInterface
{
  public:
    using ExceptionCodes = ModbusDefinitions::ExceptionCodes;

    // The server gives access to the user's data through these callbacks.
    // Return ExceptionCodes::DEFAULT_VALUE on success, or the exception to send back
    // (for example ILLEGAL_DATA_ADDRESS when the range is not available).
    using ReadRegistersCallback  = etl::delegate<ExceptionCodes(uint16_t registerAddress, uint16_t quantity, uint16_t* values)>;
    using WriteRegistersCallback = etl::delegate<ExceptionCodes(uint16_t registerAddress, uint16_t quantity, const uint16_t* values)>;

    // A callback that is not set makes the server answer that function with ILLEGAL_FUNCTION
    struct DataCallbacks {
        ReadRegistersCallback  m_readHoldingRegisters  = {};
        ReadRegistersCallback  m_readInputRegisters    = {};
        WriteRegistersCallback m_writeHoldingRegisters = {};
    };

    virtual void Start() = 0;
};

#endif // FOKKER_MODBUS_SERVER_INTERFACE_H_
