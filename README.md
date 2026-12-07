# FokkerModbusLib
Complete Static Modbus library that supports interrupt based handling

## Principles

- **Light on RAM and memory.** No heap allocation, fixed buffers sized at compile time, and nothing stored that is not needed. Every byte of RAM and flash has to earn its place.
- **(Almost) fully Modbus compliant.** Follow the Modbus specification closely, including the edge cases: exception responses, broadcasts, and limits on quantities and addresses. Where the library deliberately leaves something out, it says so.
- **Easy to integrate, while staying flexible.** A small, clear interface that is quick to get working. The user brings their own port and their own data through simple interfaces and callbacks, so the library fits any hardware and application.
- **Little overhead.** Non-blocking and driven by callbacks, so it fits interrupt-based and bare-metal systems. No threads, no busy waiting, no work that is not needed.
- **Just good, reliable C++.** Simple, readable code that does what it says. Well tested, with no undefined behaviour and no clever tricks where plain code will do.
