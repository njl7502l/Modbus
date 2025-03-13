#include "Modbus.h"

// PUBLIC ==========================================================================================

Modbus::Modbus(HardwareSerialIMXRT& serial, uint8_t txEnablePin)
    : _serial(serial), _txEnablePin(txEnablePin) {
    _status = Modbus::ModbusStatus::DISABLED;
    addSerialBuffer();
}

void Modbus::begin(unsigned long baud, byte config) {
    if (_txEnablePin != 255) _serial.transmitterEnable(_txEnablePin);
    _serial.begin(baud, config);

    // キューをクリア
    _requestQueue.clear();

    _inProgressRequest.reset();
    _plainResponseBuffer.clear();
    _consecutiveTransactionErrorCount = 0;
    _elapsedLastTransactionErrorTime  = 0;
    _elapsedLastYieldTime             = 0;

    _serial.clear();

    _status = Modbus::ModbusStatus::IDLE;
}

void Modbus::end() {
    _serial.end();
    _status = Modbus::ModbusStatus::DISABLED;
}

// 定期呼び出し。ノンブロッキングに書いたつもり。
void Modbus::yield() {
    if (_elapsedLastYieldTime > 10) {  // 10ms以上経過していたらエラー
        notifyError(SystemError::TOO_LONG_YIELD_INTERVAL);
    }
    _elapsedLastYieldTime = 0;  // タイマーリセット

    switch (_status) {
        case Modbus::ModbusStatus::DISABLED:
            return;
        case Modbus::ModbusStatus::IDLE:
            sendQueuedRequest();  // リクエスト送信
            return;
        case Modbus::ModbusStatus::WAITING_RESPONSE:
            waitingResponse();  // リクエスト受信
            return;
        case Modbus::ModbusStatus::WAITING_TURNAROUND:
            turnaround();  // ブロードキャスト後のturnaround時間のwait
            return;
        case Modbus::ModbusStatus::SILENT_INTERVAL:
            silentInterval();
            return;
        default:
            return;
    }
}

bool Modbus::isOperational() {
    // disable以外ならtrue
    return (_status != Modbus::ModbusStatus::DISABLED);
}

// 新規リクエストのqueueへの追加(replaceableな同一IDへのリクエストがあった場合は置き換え)
void Modbus::enqueueRequest(const Request& request) {
    if (!request.isValid()) {
        Serial.println("Invalid request data. Request not added to queue.");
        if (request.onCanceled) request.onCanceled();
        return;
    }

    // リクエストが置換可能かチェック
    for (auto it = _requestQueue.begin(); it != _requestQueue.end(); ++it) {
        if (*(*it) == request && (*it)->replaceable) {  // replaceable且つidが一致する要素があった場合
            if ((*it)->onCanceled) (*it)->onCanceled();
            // 要素を置換（クローンを作成して置き換え）
            *it = std::unique_ptr<Request>(request.clone());
            return;
        }
    }

    _requestQueue.push_back(std::unique_ptr<Request>(request.clone()));

    // キューにリクエストが溜まりすぎるのを防ぐ
    if (_requestQueue.size() > 100) {
        notifyError(SystemError::REQUEST_QUEUE_OVERFLOW);
        if (_requestQueue.front()->onCanceled) _requestQueue.front()->onCanceled();
        _requestQueue.pop_front();
    }
}

// 緊急性が高いリクエストをの場合はこっちのメソッドでQueue先頭にリクエストを配置
void Modbus::insertPriorityRequest(const Request& request) {
    if (!request.isValid()) {
        Serial.println("Invalid request data. Request not added to queue.");
        if (request.onCanceled) request.onCanceled();
        return;
    }

    _requestQueue.push_front(std::unique_ptr<Request>(request.clone()));
}

// 特定のslaveIdを持つすべてのリクエストをキャンセルする
void Modbus::cancelRequestsById(uint8_t targetSlaveId) {
    // 進行中のリクエストのチェック
    if (_inProgressRequest && _inProgressRequest->slaveId == targetSlaveId) {
        // 進行中のリクエストをキャンセルすることはできないため、警告を出力
        Serial.printf("Warning: Cannot cancel in-progress request with slaveId %d\n", targetSlaveId);
    }

    // キュー内のリクエストをチェック
    size_t canceledCount = 0;
    auto   it            = _requestQueue.begin();
    while (it != _requestQueue.end()) {
        if ((*it)->slaveId == targetSlaveId) {
            // キャンセルコールバックを呼び出し
            if ((*it)->onCanceled) {
                (*it)->onCanceled();
            }
            // リクエストを削除
            it = _requestQueue.erase(it);
            canceledCount++;
        } else {
            ++it;
        }
    }

    if (canceledCount > 0) {
        Serial.printf("Canceled %d requests with slaveId %d\n", canceledCount, targetSlaveId);
    }
}

void Modbus::setErrorCallback(ErrorCallback callback) {
    _errorCallback = callback;
}

// for debug
void Modbus::printStatus() {
    Serial.print("[Modbus]");
    Serial.print(" _status: ");
    switch (_status) {
        case Modbus::ModbusStatus::DISABLED:
            Serial.print("DISABLED");
            break;
        case Modbus::ModbusStatus::IDLE:
            Serial.print("IDLE");
            break;
        case Modbus::ModbusStatus::WAITING_RESPONSE:
            Serial.print("WAITING_RESPONSE");
            break;
        case Modbus::ModbusStatus::WAITING_TURNAROUND:
            Serial.print("WAITING_TURNAROUND");
            break;
        case Modbus::ModbusStatus::SILENT_INTERVAL:
            Serial.print("SILENT_INTERVAL");
            break;
        default:
            Serial.print("UNKNOWN");
            break;
    }
    Serial.print(", queuedRequests: ");
    Serial.print(_requestQueue.size());
    Serial.print(", plainResponseBuffer: ");
    Serial.print(_plainResponseBuffer.size());
    Serial.println();
}

// PRIVATE =========================================================================================

uint8_t Modbus::_serialRxBuffers[8][256];
uint8_t Modbus::_serialTxBuffers[8][256];

void Modbus::addSerialBuffer() {
    if (&_serial == &Serial1) {
        _serial.addMemoryForRead(_serialRxBuffers[0], sizeof(_serialRxBuffers[0]));
        _serial.addMemoryForWrite(_serialTxBuffers[0], sizeof(_serialTxBuffers[0]));
    } else if (&_serial == &Serial2) {
        _serial.addMemoryForRead(_serialRxBuffers[1], sizeof(_serialRxBuffers[1]));
        _serial.addMemoryForWrite(_serialTxBuffers[1], sizeof(_serialTxBuffers[1]));
    } else if (&_serial == &Serial3) {
        _serial.addMemoryForRead(_serialRxBuffers[2], sizeof(_serialRxBuffers[2]));
        _serial.addMemoryForWrite(_serialTxBuffers[2], sizeof(_serialTxBuffers[2]));
    } else if (&_serial == &Serial4) {
        _serial.addMemoryForRead(_serialRxBuffers[3], sizeof(_serialRxBuffers[3]));
        _serial.addMemoryForWrite(_serialTxBuffers[3], sizeof(_serialTxBuffers[3]));
    } else if (&_serial == &Serial5) {
        _serial.addMemoryForRead(_serialRxBuffers[4], sizeof(_serialRxBuffers[4]));
        _serial.addMemoryForWrite(_serialTxBuffers[4], sizeof(_serialTxBuffers[4]));
    } else if (&_serial == &Serial6) {
        _serial.addMemoryForRead(_serialRxBuffers[5], sizeof(_serialRxBuffers[5]));
        _serial.addMemoryForWrite(_serialTxBuffers[5], sizeof(_serialTxBuffers[5]));
    } else if (&_serial == &Serial7) {
        _serial.addMemoryForRead(_serialRxBuffers[6], sizeof(_serialRxBuffers[6]));
        _serial.addMemoryForWrite(_serialTxBuffers[6], sizeof(_serialTxBuffers[6]));
    } else if (&_serial == &Serial8) {
        _serial.addMemoryForRead(_serialRxBuffers[7], sizeof(_serialRxBuffers[7]));
        _serial.addMemoryForWrite(_serialTxBuffers[7], sizeof(_serialTxBuffers[7]));
    }
}

// リクエストを送信する
void Modbus::sendQueuedRequest() {
    if (_requestQueue.empty()) return;

    // 処理するリクエストを取り出す
    _inProgressRequest = std::move(_requestQueue.front());
    _requestQueue.pop_front();

    auto originalOnError   = _inProgressRequest->onError;
    auto originalOnSuccess = _inProgressRequest->onSuccess;

    _inProgressRequest->onError = [this, originalOnError](std::vector<Request::TransactionError> errors) {
        if (originalOnError) originalOnError(errors);
        this->recordTransactionError();
    };

    _inProgressRequest->onSuccess = [this, originalOnSuccess]() {
        if (originalOnSuccess) originalOnSuccess();
        this->resetTransactionErrorCounters();
    };

    if (_inProgressRequest->onBegin) _inProgressRequest->onBegin();

    std::vector<uint8_t> plainRequestBuffer = _inProgressRequest->buildRequestQuery();

    // 送信前に受信バッファクリア
    _serial.clear();
    _plainResponseBuffer.clear();
    _plainResponseBuffer.reserve(_inProgressRequest->getExpectedResponseLength());

    // データ送信
    for (uint8_t value : plainRequestBuffer) {
        _serial.write(value);
    }

    // broadcast要求ならステータスをTURNAROUNDへ。
    if (_inProgressRequest->isBroadcast()) {
        _status = Modbus::ModbusStatus::WAITING_TURNAROUND;
    } else {
        _status = Modbus::ModbusStatus::WAITING_RESPONSE;
    }
    _elapsedSinceLastRequest = 0;  // タイムアウトタイマーをリセット
}

// レスポンスの受信
void Modbus::waitingResponse() {
    // データが利用可能かどうかを確認
    while (_serial.available()) {
        uint8_t byteReceived = _serial.read();
        // バッファにバイトを追加
        _plainResponseBuffer.push_back(byteReceived);

        // 完全なレスポンスを受信したかどうかをチェック
        if (_inProgressRequest && _inProgressRequest->isCompleteResponse(_plainResponseBuffer)) {
            // レスポンスを処理
            _inProgressRequest->processResponse(_plainResponseBuffer);

            // バッファをクリア
            _plainResponseBuffer.clear();

            // ステータスを更新
            _elapsedSilentInterval = 0;
            _status                = Modbus::ModbusStatus::SILENT_INTERVAL;
            return;
        }
    }

    // タイムアウトのチェック
    if (_elapsedSinceLastRequest >= RESPONSE_TIMEOUT_MS) {
        if (_inProgressRequest) {
            _inProgressRequest->processTimeout();
        }

        // バッファをクリア
        _plainResponseBuffer.clear();

        // ステータスを更新
        _inProgressRequest.reset();
        _status = Modbus::ModbusStatus::IDLE;
    }
}

// broadcast後はturnaround時間を待つ必要がある。
void Modbus::turnaround(void) {
    // turnaround時間が過ぎたらIDLEに戻す
    if (_elapsedSinceLastRequest > TURNAROUND_MS) {
        if (_inProgressRequest->onComplete) _inProgressRequest->onComplete();
        _inProgressRequest.reset();
        _status = Modbus::ModbusStatus::IDLE;
    }
}

// 次のコマンド送信まで最低サイレントインターバル時間(3.5CT)を待つ必要がある。
void Modbus::silentInterval(void) {
    // サイレントインターバル時間が過ぎたらIDLEに戻す
    if (_elapsedSilentInterval > SILENT_INTERVAL_US) {
        if (_inProgressRequest->onComplete) _inProgressRequest->onComplete();
        _inProgressRequest.reset();
        _status = Modbus::ModbusStatus::IDLE;
    }
}

// SysError関連実装 ================================================================================
void Modbus::notifyError(SystemError error) {
    if (_errorCallback) {
        _errorCallback(error);
    }
}

// トランザクションエラー記録(トランザクションエラー発生時)
void Modbus::recordTransactionError() {
    _consecutiveTransactionErrorCount++;

    // 連続エラー閾値チェック
    if (_consecutiveTransactionErrorCount >= 3) {
        notifyError(Modbus::SystemError::TOO_MANY_TRANSACTION_ERROR);
    }

    // 10秒以内に2回目のエラー発生は許容しない
    else if (_elapsedLastTransactionErrorTime < 10000) {
        notifyError(Modbus::SystemError::TOO_MANY_TRANSACTION_ERROR);
    }

    _elapsedLastTransactionErrorTime = 0;
}

// トランザクションエラーカウンタリセット(成功時)
void Modbus::resetTransactionErrorCounters() {
    _consecutiveTransactionErrorCount = 0;
}


// Request =========================================================================================
Modbus::Request::Request(uint8_t functionCode)
    : _functionCode(functionCode), slaveId(255), replaceable(false) { }

// Requestの比較演算子
bool Modbus::Request::operator==(const Request& other) const {
    return slaveId == other.slaveId;
}

// isBroadcast slaveId=0ならブロードキャスト
bool Modbus::Request::isBroadcast() const {
    return slaveId == 0;
}

// リクエストクエリ全体を構築
std::vector<uint8_t> Modbus::Request::buildRequestQuery() const {
    std::vector<uint8_t> requestQuery(getRequestLength());
    appendRequestQueryHeader(requestQuery);
    appendRequestQueryBody(requestQuery);  // 派生クラスで実装
    appendRequestQueryFooter(requestQuery);
    return requestQuery;
}

// isCompleteResponse 完全なレスポンスを受信したかを確認
bool Modbus::Request::isCompleteResponse(const std::vector<uint8_t>& responseBuffer) const {
    if (responseBuffer.size() < 5) return false;  // 最小レスポンス長は5byte

    bool isError = bitRead(responseBuffer[1], 7);
    if (isError) return true;  // エラーレスポンスなら5byteで受信完了

    return (responseBuffer.size() >= getExpectedResponseLength());
}

// calculateModbusCRC16
uint16_t Modbus::Request::calculateModbusCRC16(uint16_t crc, uint8_t data) const {
    crc ^= data;
    for (uint8_t i = 0; i < 8; i++) {
        if (crc & 0x0001) {
            crc = (crc >> 1) ^ 0xA001;
        } else {
            crc >>= 1;
        }
    }
    return crc;
}

// appendRequestQueryHeader
void Modbus::Request::appendRequestQueryHeader(std::vector<uint8_t>& requestQuery) const {
    requestQuery[0] = slaveId;
    requestQuery[1] = _functionCode;
}

// appendRequestQueryFooter
void Modbus::Request::appendRequestQueryFooter(std::vector<uint8_t>& requestQuery) const {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < requestQuery.size() - 2; i++) {
        crc = calculateModbusCRC16(crc, requestQuery[i]);
    }

    requestQuery[requestQuery.size() - 2] = lowWord(crc);
    requestQuery[requestQuery.size() - 1] = highWord(crc);
}

// appendRequestQueryBody
void Modbus::ReadRegisterRequest::appendRequestQueryBody(std::vector<uint8_t>& requestQuery) const {
    requestQuery[2]  = highWord(readAddress);
    requestQuery[3]  = lowWord(readAddress);
    uint16_t readQty = static_cast<uint16_t>(readStoragePtrs.size());
    requestQuery[4]  = highWord(readQty);
    requestQuery[5]  = lowWord(readQty);
}

void Modbus::WriteRegisterRequest::appendRequestQueryBody(std::vector<uint8_t>& requestQuery) const {
    requestQuery[2] = highWord(writeAddress);
    requestQuery[3] = lowWord(writeAddress);
    requestQuery[4] = highWord(writeValue);
    requestQuery[5] = lowWord(writeValue);
}

void Modbus::DiagnosticRequest::appendRequestQueryBody(std::vector<uint8_t>& requestQuery) const {
    requestQuery[2] = highWord(subCode);
    requestQuery[3] = lowWord(subCode);
    requestQuery[4] = highWord(data);
    requestQuery[5] = lowWord(data);
}

void Modbus::WriteMultipleRegisterRequest::appendRequestQueryBody(std::vector<uint8_t>& requestQuery) const {
    requestQuery[2]   = highWord(writeAddress);
    requestQuery[3]   = lowWord(writeAddress);
    uint16_t writeQty = static_cast<uint16_t>(writeBuffer.size());
    requestQuery[4]   = highWord(writeQty);
    requestQuery[5]   = lowWord(writeQty);
    uint8_t byteCount = writeQty * 2;
    requestQuery[6]   = byteCount;
    for (size_t i = 0; i < writeBuffer.size(); i++) {
        requestQuery[7 + i * 2] = highWord(writeBuffer[i]);
        requestQuery[8 + i * 2] = lowWord(writeBuffer[i]);
    }
}

void Modbus::ReadWriteMultipleRegisterRequest::appendRequestQueryBody(std::vector<uint8_t>& requestQuery) const {
    // read部
    requestQuery[2]  = highWord(readAddress);
    requestQuery[3]  = lowWord(readAddress);
    uint16_t readQty = static_cast<uint16_t>(readStoragePtrs.size());
    requestQuery[4]  = highWord(readQty);
    requestQuery[5]  = lowWord(readQty);
    // write部
    requestQuery[6]   = highWord(writeAddress);
    requestQuery[7]   = lowWord(writeAddress);
    uint16_t writeQty = static_cast<uint16_t>(writeBuffer.size());
    requestQuery[8]   = highWord(writeQty);
    requestQuery[9]   = lowWord(writeQty);
    uint8_t byteCount = writeQty * 2;
    requestQuery[10]  = byteCount;
    for (size_t i = 0; i < writeBuffer.size(); i++) {
        requestQuery[11 + i * 2] = highWord(writeBuffer[i]);
        requestQuery[12 + i * 2] = lowWord(writeBuffer[i]);
    }
}

// isValid
bool Modbus::Request::isValid() const {
    // slaveIdの範囲は247まで(unsignedなので下限チェックは行わない)
    // Modbus規約よりメッセージ長は256byteを超えてはならない
    return (slaveId <= 247) && getRequestLength() <= 256 && getExpectedResponseLength() <= 256;
}

bool Modbus::ReadRegisterRequest::isValid() const {
    // broadcastなし
    return Request::isValid() && !isBroadcast() && (readStoragePtrs.size() > 0);
}

bool Modbus::DiagnosticRequest::isValid() const {
    // broadcastなし
    // subCodeの取れる範囲は0-21
    return Request::isValid() && !isBroadcast() && (subCode >= 0 && subCode <= 21);
}

bool Modbus::WriteMultipleRegisterRequest::isValid() const {
    return Request::isValid() && (writeBuffer.size() > 0);
}

bool Modbus::ReadWriteMultipleRegisterRequest::isValid() const {
    // broadcastなし
    return Request::isValid() && !isBroadcast()
           && (readStoragePtrs.size() > 0) && (writeBuffer.size() > 0);
}

// getRequestLength
size_t Modbus::ReadRegisterRequest::getRequestLength() const {
    return 8;
}

size_t Modbus::WriteRegisterRequest::getRequestLength() const {
    return 8;
}

size_t Modbus::DiagnosticRequest::getRequestLength() const {
    return 8;
}

size_t Modbus::WriteMultipleRegisterRequest::getRequestLength() const {
    return 7 + (writeBuffer.size() * 2) + 2;
}

size_t Modbus::ReadWriteMultipleRegisterRequest::getRequestLength() const {
    return 11 + (writeBuffer.size() * 2) + 2;
}

// getExpectedResponseLength
size_t Modbus::ReadRegisterRequest::getExpectedResponseLength() const {
    // サーバアドレス(slaveId)[1 byte] + functionCode[1 byte] + データバイト数(N)[1 byte] + データ[N byte] + CRC[2 byte]
    return 3 + (readStoragePtrs.size() * 2) + 2;
}

size_t Modbus::WriteRegisterRequest::getExpectedResponseLength() const {
    return 8;
}

size_t Modbus::DiagnosticRequest::getExpectedResponseLength() const {
    return 8;
}

size_t Modbus::WriteMultipleRegisterRequest::getExpectedResponseLength() const {
    return 8;
}

size_t Modbus::ReadWriteMultipleRegisterRequest::getExpectedResponseLength() const {
    // サーバアドレス(slaveId)[1 byte] + functionCode[1 byte] + データバイト数(N)[1 byte] + データ[N byte] + CRC[2 byte]
    return 3 + (readStoragePtrs.size() * 2) + 2;
}

// inspectResponse
std::vector<Modbus::Request::TransactionError> Modbus::Request::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors;
    // 独自実装エラー: 0xE1 直前のリクエストと違うslaveIdからのレスポンス
    if (slaveId != responseBuffer[0]) errors.push_back(TransactionError::INVALID_SLAVE_ID);
    // 独自実装エラー: 0xE2 直前のリクエストと違うファンクションコードでのレスポンス
    if (_functionCode != (responseBuffer[1] & 0x7F)) errors.push_back(TransactionError::INVALID_FUNCTION);

    if (bitRead(responseBuffer[1], 7)) {
        // Modbus標準エラー発生時
        errors.push_back(static_cast<TransactionError>(responseBuffer[2]));
        // 独自実装エラー: 0xE5 データ不整合
        if (responseBuffer.size() != 5) {
            // エラーレスポンスなのにデータ長が5byteではない
            errors.push_back(TransactionError::INVALID_DATA);
        } else if (responseBuffer[2] < 0x01 || responseBuffer[2] > 0x08) {
            // エラーサブコードが0x01-0x08の範囲外
            errors.push_back(TransactionError::INVALID_DATA);
        }
    } else if (getExpectedResponseLength() != responseBuffer.size()) {
        // 独自実装エラー: 0xE5 データ不整合 正常レスポンスだがレスポンス長が期待する長さと違う
        errors.push_back(TransactionError::INVALID_DATA);
    }

    // 独自実装エラー: 0xE4 CRC演算結果不整合
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < (responseBuffer.size() - 2); i++) {
        crc = calculateModbusCRC16(crc, responseBuffer[i]);
    }
    if (lowWord(crc) != responseBuffer[responseBuffer.size() - 2]
        || highWord(crc) != responseBuffer[responseBuffer.size() - 1]) {
        errors.push_back(TransactionError::INVALID_CRC);
    }

    return errors;
}

std::vector<Modbus::Request::TransactionError> Modbus::ReadRegisterRequest::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = Request::inspectResponse(responseBuffer);
    if (!errors.empty()) return errors;

    // データバイト数と受信データ数が合わない
    // responseBuffer[2]がデータバイト数。responseBuffer[2]までのヘッダ + データ + CRC(2byte)
    if (responseBuffer.size() != (3 + static_cast<size_t>(responseBuffer[2]) + 2)) {
        errors.push_back(TransactionError::INVALID_DATA);
    } else if (responseBuffer[2] < 1 || responseBuffer[2] > 250) {
        // レジスタ数が1-250の範囲外。250バイト(=125レジスタ)以上のreadレスポンスは帰ってこない
        errors.push_back(TransactionError::INVALID_DATA);
    }

    return errors;
}

std::vector<Modbus::Request::TransactionError> Modbus::WriteRegisterRequest::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = Request::inspectResponse(responseBuffer);
    if (!errors.empty()) return errors;

    if (word(responseBuffer[2], responseBuffer[3]) != writeAddress
        || word(responseBuffer[4], responseBuffer[5]) != writeValue) {
        // 独自実装エラー: 0xE5 データ不整合 データはオウム返しのはず。
        errors.push_back(TransactionError::INVALID_DATA);
    }

    return errors;
}

std::vector<Modbus::Request::TransactionError> Modbus::DiagnosticRequest::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = Request::inspectResponse(responseBuffer);
    if (!errors.empty()) return errors;

    if (word(responseBuffer[2], responseBuffer[3]) != subCode
        || word(responseBuffer[4], responseBuffer[5]) != data) {
        // 独自実装エラー: 0xE5 データ不整合 データはオウム返しのはず。
        errors.push_back(TransactionError::INVALID_DATA);
    }

    return errors;
}

std::vector<Modbus::Request::TransactionError> Modbus::WriteMultipleRegisterRequest::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = Request::inspectResponse(responseBuffer);
    if (!errors.empty()) return errors;

    if (word(responseBuffer[2], responseBuffer[3]) != writeAddress
        || word(responseBuffer[4], responseBuffer[5]) != static_cast<uint16_t>(writeBuffer.size())) {
        // 独自実装エラー: 0xE5 データ不整合
        errors.push_back(TransactionError::INVALID_DATA);
    }

    return errors;
}

std::vector<Modbus::Request::TransactionError> Modbus::ReadWriteMultipleRegisterRequest::inspectResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = Request::inspectResponse(responseBuffer);
    if (!errors.empty()) return errors;

    // データバイト数と受信データ数が合わない
    // responseBuffer[2]がデータバイト数。responseBuffer[2]までのヘッダ + データ + CRC(2byte)
    if (responseBuffer.size() != (3 + static_cast<size_t>(responseBuffer[2]) + 2)) {
        errors.push_back(TransactionError::INVALID_DATA);
    } else if (responseBuffer[2] < 1 || responseBuffer[2] > 250) {
        // レジスタ数が1-250の範囲外。250バイト(=125レジスタ)以上のreadレスポンスは帰ってこない
        errors.push_back(TransactionError::INVALID_DATA);
    }

    return errors;
}

// storeReadValues
void Modbus::Request::storeReadValues(const std::vector<uint8_t>& responseBuffer) const {
    // デフォルトでは何もしない
}

void Modbus::ReadRegisterRequest::storeReadValues(const std::vector<uint8_t>& responseBuffer) const {
    // byteIndex: 3, 5 ... responseBuffer[2] - 1, responseBuffer[2] + 1
    // ptrIndex : 0, 1 ... responseBuffer[2]/2 - 2, responseBuffer[2]/2 - 1
    for (size_t byteIndex = 3, ptrIndex = 0; byteIndex < 3 + static_cast<size_t>(responseBuffer[2]); byteIndex += 2, ptrIndex++) {
        // ポインタ経由で実際の変数に値を設定
        if (ptrIndex < readStoragePtrs.size()) {
            uint16_t* targetPtr = readStoragePtrs[ptrIndex];
            if (targetPtr) {
                *targetPtr = word(responseBuffer[byteIndex], responseBuffer[byteIndex + 1]);
            }
        }
    }
}

void Modbus::ReadWriteMultipleRegisterRequest::storeReadValues(const std::vector<uint8_t>& responseBuffer) const {
    // byteIndex: 3, 5 ... responseBuffer[2] - 1, responseBuffer[2] + 1
    // ptrIndex : 0, 1 ... responseBuffer[2]/2 - 2, responseBuffer[2]/2 - 1
    for (size_t byteIndex = 3, ptrIndex = 0; byteIndex < 3 + static_cast<size_t>(responseBuffer[2]); byteIndex += 2, ptrIndex++) {
        // ポインタ経由で実際の変数に値を設定
        if (ptrIndex < readStoragePtrs.size()) {
            uint16_t* targetPtr = readStoragePtrs[ptrIndex];
            if (targetPtr) {
                *targetPtr = word(responseBuffer[byteIndex], responseBuffer[byteIndex + 1]);
            }
        }
    }
}

// processResponse
void Modbus::Request::processResponse(const std::vector<uint8_t>& responseBuffer) const {
    std::vector<TransactionError> errors = inspectResponse(responseBuffer);
    if (errors.empty()) {
        storeReadValues(responseBuffer);
        if (onSuccess) onSuccess();
    } else {
        if (onError) onError(errors);
    }
    if (onComplete) onComplete();
}

// processTimeout
void Modbus::Request::processTimeout() const {
    if (onError) onError({ TransactionError::RESPONSE_TIMEOUT });
    if (onComplete) onComplete();
}

// コンストラクタの実装
Modbus::ReadRegisterRequest::ReadRegisterRequest()
    : Request(3) { }  // ReadRegisterリクエストのファンクションコードは3

Modbus::WriteRegisterRequest::WriteRegisterRequest()
    : Request(6) { }  // WriteRegisterリクエストのファンクションコードは6

Modbus::DiagnosticRequest::DiagnosticRequest()
    : Request(8) { }  // Diagnosticリクエストのファンクションコードは8

Modbus::WriteMultipleRegisterRequest::WriteMultipleRegisterRequest()
    : Request(16) { }  // WriteMultipleRegisterリクエストのファンクションコードは16

Modbus::ReadWriteMultipleRegisterRequest::ReadWriteMultipleRegisterRequest()
    : Request(23) { }  // ReadWriteMultipleRegisterリクエストのファンクションコードは23

// 便利関数群の実装
uint8_t Modbus::lowWord(uint16_t word) {
    return static_cast<uint8_t>(word & 0xFF);
}

uint8_t Modbus::highWord(uint16_t word) {
    return static_cast<uint8_t>((word >> 8) & 0xFF);
}

uint16_t Modbus::word(uint8_t highByte, uint8_t lowByte) {
    return (static_cast<uint16_t>(highByte) << 8) | lowByte;
}
