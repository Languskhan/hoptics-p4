#pragma once
// MeshCore passes an SPIClass* to std_init(); Hoptics P4 passes NULL and drives SPI through its own RadioLib HAL.
class SPIClass { public: void begin(int = -1, int = -1, int = -1, int = -1) {} };
