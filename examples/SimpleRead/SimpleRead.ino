#include <Modbus.h>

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
    sendReadRequest(0x0100, &readValue);
    modbus.yield();
}

void loop() {
    yield();

    // 状態表示（デバッグ用）
    static uint32_t lastStatusTime = 0;
    if (millis() - lastStatusTime > 200) {
        // modbus.printStatus();
        lastStatusTime = millis();

        Serial.print("readValue: ");
        Serial.println(readValue);
    }
}

// 読み取りリクエストを送信
void sendReadRequest(uint16_t address, uint16_t* readValue) {
    // 一時的なリクエストオブジェクトを作成
    Modbus::ReadRegisterRequest request;

    request.slaveId         = 1;
    request.readAddress     = address;
    request.readStoragePtrs = { readValue };
    request.replaceable     = true;
    request.onError         = [address](std::vector<Modbus::Request::TransactionError> errors) {
        Serial.print("[READ ERROR] ");
        Serial.print("Address: 0x");
        Serial.println(address, HEX);

        for (auto err : errors) {
            Serial.print("  Error code: 0x");
            Serial.println(err, HEX);
        }
    };
    request.onSuccess = [address]() {
        Serial.print("[READ SUCCESS] ");
        Serial.print("Address: 0x");
        Serial.println(address, HEX);
    };

    modbus.enqueueRequest(request);
}
