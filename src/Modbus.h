#ifndef MODBUS_H
#define MODBUS_H

#include <Arduino.h>
#include <vector>
#include <deque>
#include <map>
#include <functional>
#include <memory>

class Modbus {
public:
    // 前方宣言
    class Request;

    Modbus(HardwareSerialIMXRT &serial, uint8_t txEnablePin = 255);

    void begin(unsigned long baud, byte config);
    void end();
    void yield();
    bool isOperational();

    // リクエストはコピーして内部で管理
    void enqueueRequest(const Request &request);
    void insertPriorityRequest(const Request &request);

    // 特定のslaveIdを持つすべてのリクエストをキャンセルする
    void cancelRequestsById(uint8_t targetSlaveId);

    // デバック用
    void printStatus();

    // SystemError関連 ========================================
    enum class SystemError : uint8_t {
        TOO_MANY_TRANSACTION_ERROR = 0x01,
        TOO_LONG_YIELD_INTERVAL    = 0x02,
        REQUEST_QUEUE_OVERFLOW     = 0x03
    };

    // エラー通知用コールバック型定義
    using ErrorCallback = std::function<void(SystemError error)>;

    // エラーコールバック設定
    void setErrorCallback(ErrorCallback callback);
    // ======================================================

    // リクエスト用基底クラス
    class Request {
    private:
        const uint8_t _functionCode;

    public:
        enum TransactionError : uint8_t {
            // Modbus標準エラー
            ILLEGAL_FUNCTION     = 0x01,
            ILLEGAL_DATA_ADDRESS = 0x02,
            ILLEGAL_DATA_VALUE   = 0x03,
            SLAVE_DEVICE_FAILURE = 0x04,
            ACKNOWLEDGE          = 0x05,
            SLAVE_DEVICE_BUSY    = 0x06,
            NEGATIVE_ACKNOWLEDGE = 0x07,
            MEMORY_PARITY_ERROR  = 0x08,
            // 独自実装のエラー
            INVALID_SLAVE_ID = 0xE1,
            INVALID_FUNCTION = 0xE2,
            RESPONSE_TIMEOUT = 0xE3,
            INVALID_CRC      = 0xE4,
            INVALID_DATA     = 0xE5,
        };

        uint8_t                                            slaveId;
        bool                                               replaceable;  // 他のリクエストで上書きされても良いか
        std::function<void(void)>                          onBegin;      // プロセス開始時コールバック
        std::function<void(std::vector<TransactionError>)> onError;      // エラー時コールバック
        std::function<void(void)>                          onSuccess;    // 成功時コールバック
        std::function<void(void)>                          onComplete;   // 終了ステータスに関係なく呼ばれるコールバック
        std::function<void(void)>                          onCanceled;   // リクエストがキャンセルされた場合

    protected:
        Request(uint8_t functionCode);

    public:
        // 基底クラスのメソッド
        bool                          isBroadcast() const;
        std::vector<uint8_t>          buildRequestQuery() const;
        bool                          isCompleteResponse(const std::vector<uint8_t> &responseBuffer) const;
        void                          processResponse(const std::vector<uint8_t> &responseBuffer) const;
        void                          processTimeout() const;
        bool                          isValid() const;
        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;

        // 派生クラスで実装が必要なメソッド
        virtual size_t getRequestLength() const                                         = 0;
        virtual size_t getExpectedResponseLength() const                                = 0;
        virtual void   appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const = 0;

        // 派生クラスでオプションで実装するメソッド
        virtual void storeReadValues(const std::vector<uint8_t> &responseBuffer) const;

        // クローン用仮想メソッド（ポリモーフィックコピー）
        virtual Request *clone() const = 0;

        // 比較演算子
        bool operator==(const Request &other) const;

        // 仮想デストラクタの追加
        virtual ~Request() { }

    private:
        uint16_t calculateModbusCRC16(uint16_t crc, uint8_t data) const;
        void     appendRequestQueryHeader(std::vector<uint8_t> &requestQuery) const;
        void     appendRequestQueryFooter(std::vector<uint8_t> &requestQuery) const;
    };

    // ReadRegisterリクエスト
    class ReadRegisterRequest : public Request {
    public:
        uint16_t                readAddress;
        std::vector<uint16_t *> readStoragePtrs;  // read値はここに格納される

        ReadRegisterRequest();

        bool                          isValid() const;
        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;
        size_t                        getRequestLength() const;
        size_t                        getExpectedResponseLength() const;
        void                          appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const;
        void                          storeReadValues(const std::vector<uint8_t> &responseBuffer) const;

        // クローン実装
        Request *clone() const override {
            return new ReadRegisterRequest(*this);
        }
    };

    // WriteRegisterリクエスト
    class WriteRegisterRequest : public Request {
    public:
        uint16_t writeAddress;
        uint16_t writeValue;

        WriteRegisterRequest();

        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;
        size_t                        getRequestLength() const;
        size_t                        getExpectedResponseLength() const;
        void                          appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const;

        // クローン実装
        Request *clone() const override {
            return new WriteRegisterRequest(*this);
        }
    };

    // Diagnosticリクエスト
    class DiagnosticRequest : public Request {
    public:
        uint16_t subCode;
        uint16_t data;

        DiagnosticRequest();

        bool                          isValid() const;
        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;
        size_t                        getRequestLength() const;
        size_t                        getExpectedResponseLength() const;
        void                          appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const;

        // クローン実装
        Request *clone() const override {
            return new DiagnosticRequest(*this);
        }
    };

    // WriteMultipleRegisterリクエスト
    class WriteMultipleRegisterRequest : public Request {
    public:
        uint16_t              writeAddress;
        std::vector<uint16_t> writeBuffer;

        WriteMultipleRegisterRequest();

        bool                          isValid() const;
        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;
        size_t                        getRequestLength() const;
        size_t                        getExpectedResponseLength() const;
        void                          appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const;

        // クローン実装
        Request *clone() const override {
            return new WriteMultipleRegisterRequest(*this);
        }
    };

    // ReadWriteMultipleRegisterリクエスト
    class ReadWriteMultipleRegisterRequest : public Request {
    public:
        uint16_t                readAddress;
        std::vector<uint16_t *> readStoragePtrs;  // read値はここに格納される
        uint16_t                writeAddress;
        std::vector<uint16_t>   writeBuffer;

        ReadWriteMultipleRegisterRequest();

        bool                          isValid() const;
        std::vector<TransactionError> inspectResponse(const std::vector<uint8_t> &responseBuffer) const;
        size_t                        getRequestLength() const;
        size_t                        getExpectedResponseLength() const;
        void                          appendRequestQueryBody(std::vector<uint8_t> &requestQuery) const;
        void                          storeReadValues(const std::vector<uint8_t> &responseBuffer) const;

        // クローン実装
        Request *clone() const override {
            return new ReadWriteMultipleRegisterRequest(*this);
        }
    };

private:
    // serial用
    HardwareSerialIMXRT &_serial;
    uint8_t              _txEnablePin;
    // 各ポート用のバッファを静的メンバとして定義(teensyで使えるポートはSerial1-Serial8)
    // modbusの規約よりtx,rx各メッセージ長の最大値は256byteなのでサイズは256に制限
    static uint8_t _serialRxBuffers[8][256];
    static uint8_t _serialTxBuffers[8][256];

    // serial.readにより受信途中のレスポンスデータを格納するバッファ
    std::vector<uint8_t> _plainResponseBuffer;

    elapsedMillis              _elapsedSinceLastRequest;    // タイムアウト処理用
    static const unsigned long RESPONSE_TIMEOUT_MS = 1000;  // レスポンスタイムアウトの設定（ミリ秒）
    static const unsigned long TURNAROUND_MS       = 200;   // turnaround時間の設定値（ミリ秒）

    elapsedMicros              _elapsedSilentInterval;     // サイレントインターバル処理用
    static const unsigned long SILENT_INTERVAL_US = 2500;  // 最低3.5文字時間

    // クラスのステータス
    enum ModbusStatus {
        DISABLED,
        IDLE,
        WAITING_RESPONSE,
        WAITING_TURNAROUND,
        SILENT_INTERVAL,
    } _status;

    std::deque<std::unique_ptr<Request>> _requestQueue;       // unique_ptrでリクエストを管理
    std::unique_ptr<Request>             _inProgressRequest;  // 処理中のリクエスト

    // SystemError関連 ========================================
    // エラー監視用変数
    ErrorCallback _errorCallback;
    uint8_t       _consecutiveTransactionErrorCount;
    elapsedMillis _elapsedLastYieldTime;
    elapsedMillis _elapsedLastTransactionErrorTime;

    // エラー通知用内部メソッド
    void notifyError(SystemError error);

    // トランザクションエラー記録用メソッド
    void recordTransactionError();
    void resetTransactionErrorCounters();
    // ======================================================
    void addSerialBuffer();

    // yieldで呼び出し
    void sendQueuedRequest();  // キューにリクエストがあれば送信する
    void waitingResponse();    // バスのレスポンスを監視する
    void turnaround();         // broadcast後のturnaround時間の待機
    void silentInterval();     // サイレントインターバル

    // 便利関数群
    static uint8_t  lowWord(uint16_t word);
    static uint8_t  highWord(uint16_t word);
    static uint16_t word(uint8_t highWord, uint8_t lowWord);
};

#endif  // MODBUS_H
