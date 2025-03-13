#include "Modbus.h"

IntervalTimer processModbus;
Modbus        modbus(Serial6, 26);
uint16_t      readValue = 0;

void setup() {
    Serial.begin(115200);
    while (!Serial) delay(10);  // シリアルポートが開くまで待機

    Serial.println("Modbus RTU Client starting...");

    modbus.setErrorCallback([](Modbus::SystemError error) {
        Serial.print("[MODBUS ERROR] ");
        Serial.println(static_cast<uint8_t>(error), HEX);
    });

    // 115200bps、8データビット、パリティEven、1ストップビットでModbusを初期化
    modbus.begin(115200, SERIAL_8E1);

    processModbus.begin(processModbusFunc, 2000);  // 500Hz呼び出し
}

void processModbusFunc() {
    sendWriteRequest(0x0001, 1);
    modbus.yield();
}

void loop() {
    yield();
}

void sendWriteRequest(uint16_t address, uint16_t params) {
    Modbus::WriteRegisterRequest request;

    request.slaveId      = 1;
    request.writeAddress = address;
    request.writeValue   = params;
    request.replaceable  = true;
    request.onSuccess    = [address]() {
        Serial.print("[WRITE SUCCESS] ");
        Serial.println(address, HEX);
    };
    request.onError = [address](std::vector<Modbus::Request::TransactionError> errors) {
        Serial.print("[WRITE ERROR] ");
        Serial.println(address, HEX);
        for (auto err : errors) {
            Serial.print("  Error code: 0x");
            Serial.println(err, HEX);
        }
    };

    modbus.enqueueRequest(request);
}
