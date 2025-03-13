# Teensy Modbus Library

## 概要

Teensy Modbus Library は、Teensy4.1 マイクロコントローラ向けに設計された非同期・ノンブロッキングな Modbus RTU 通信のための C++ライブラリです。標準的な Modbus プロトコルに準拠し、様々な Modbus リクエストタイプをサポートしています。

## 特徴

- **ノンブロッキング設計**: `yield()` メソッドを定期的に呼び出すことで、Modbus の処理中も他の処理を実行可能
- **非同期処理**: 各リクエストにコールバック関数を設定可能
- **リクエストキュー**: 複数のリクエストを登録し、順次処理
- **優先リクエスト**: 緊急性の高いリクエストを優先的に処理
- **エラーハンドリング**: インスタンスレベルでのエラーとリクエストレベルでのレイヤを分けた管理・Modbus 標準エラーと独自エラーの詳細な処理
- **内部メモリ管理**: リクエストはライブラリ内部でコピーして管理されるため、メモリ管理の心配が不要

## サポートする Modbus ファンクション

- Read Holding Registers (FC=3)
- Write Single Register (FC=6)
- Diagnostic (FC=8)
- Write Multiple Registers (FC=16)
- Read/Write Multiple Registers (FC=23)

## インストール方法

1. このリポジトリをクローンまたはダウンロードします
2. `Modbus.h`と`Modbus.cpp`ファイルを Arduino プロジェクトに追加します

## 基本的な使い方

```cpp
#include "Modbus.h"

// Serial1を使用してModbusインスタンスを作成（txEnablePinを指定）
Modbus modbus(Serial1, 2);

void setup() {
    Serial.begin(115200);

    // 9600bps、8データビット、パリティなし、1ストップビットでModbusを初期化
    modbus.begin(9600, SERIAL_8N1);
}

void loop() {
    // 定期的にモジュールの処理を行う（非同期処理のため）
    modbus.yield();

    // その他の処理...
    delay(2);
}
```

> [!WARNING]
> modbus.yield()呼び出し周期はシステムオーバーヘッドやバスの利用効率の観点から 0.5-5ms の範囲内としてください。
> modbus.yield()呼び出し周期が 10ms を超えると`SystemError::TOO_LONG_YIELD_INTERVAL`を出す仕様としてます。

## リクエストの作成と送信

### 主な特徴

- リクエストはライブラリ内部でコピーして管理
- リクエストは一時変数として作成可能
- enqueueRequest() によって受け付けたリクエストはインスタンス内で管理されるためスコープを抜けた後もリクエストは安全に処理される

### 単一・複数レジスタの読み取り

```cpp
// 読んだ値が返ってくる変数はスコープ外に置く
uint16_t readValue = 0;
void sendReadRequest() {
    Modbus::ReadRegisterRequest request;
    request.slaveId = 1;
    request.readAddress = 0x0000;
    request.readStoragePtrs = {&readValue};
    request.onSuccess = []() {
        Serial.print("Read value: ");
        Serial.println(readValue);
    };
    // requestはコピーされるので渡したあとは管理しなくてOK
    modbus.enqueueRequest(request);
}
```

### 単一レジスタの書き込み

```cpp
void sendWriteRequest() {
    Modbus::WriteRegisterRequest request;
    request.slaveId = 1;
    request.writeAddress = 0x0000;
    request.writeValue = 0xDEAD;
    request.onSuccess = []() {
        Serial.println("Write successful!");
    };
    // requestはコピーされるので渡したあとは管理しなくてOK
    modbus.enqueueRequest(request);
}
```

### 複数レジスタの書き込み

```cpp
void sendMultipleWriteRequest() {
    Modbus::WriteMultipleRegisterRequest request;
    request.slaveId = 1;
    request.writeAddress = 0x0000;
    request.writeBuffer = {0xDEAD, 0xBEEF};
    request.onSuccess = []() {
        Serial.println("Multiple write successful!");
    };
    // requestはコピーされるので渡したあとは管理しなくてOK
    modbus.enqueueRequest(request);
}
```

### 読み書き同時実行

```cpp
// 読んだ値が返ってくる変数はスコープ外に置く
uint16_t readValue1 = 0;
uint16_t readValue2 = 0;
void sendReadWriteRequest() {
    Modbus::ReadWriteMultipleRegisterRequest request;
    request.slaveId = 1;
    request.readAddress = 0x0000;
    request.readStoragePtrs = {&readValue1, &readValue2};
    request.writeAddress = 0x0020;
    request.writeBuffer = {0xDEAD, 0xBEEF};
    request.onSuccess = []() {
        Serial.print("Read values: ");
        Serial.print(readValue1);
        Serial.print(", ");
        Serial.println(readValue2);
    };
    // requestはコピーされるので渡したあとは管理しなくてOK
    modbus.enqueueRequest(request);
}
```

> [!WARNING]
> 内部リクエストキューの最大サイズは 100 です。
> 何等か理由により処理が追いつかずキュー上のリクエストが 100 以上溜まった場合、`SystemError::REQUEST_QUEUE_OVERFLOW`が発生し、キュー先頭の(最も古い)リクエストがキャンセルされます。

## Request のコールバック関数

各リクエストには、通信の各段階で自動的に呼び出されるコールバック関数を設定できます。これにより、非同期通信の各ステージで適切な処理を実行することができます。

| コールバック | 呼び出しタイミング                                                | パラメータ                                               |
| ------------ | ----------------------------------------------------------------- | -------------------------------------------------------- |
| `onBegin`    | リクエスト送信開始時                                              | なし                                                     |
| `onSuccess`  | 正常なレスポンスが帰ってきたとき                                  | なし                                                     |
| `onError`    | エラー発生時                                                      | `std::vector<TransactionError>` - 発生したエラーのリスト |
| `onComplete` | 送信したリクエストに関する全ての処理が完了した時（成否問わず）    | なし                                                     |
| `onCanceled` | リクエストがキャンセルされた場合 (上書き or バッファ上限オーバ等) | なし                                                     |

```cpp
// コールバック関数の使用例
Modbus::ReadRegisterRequest request;
request.slaveId = 1;
request.readAddress = 0x0000;
request.readStoragePtrs = {&readValue};

// リクエスト送信開始時のコールバック
request.onBegin = []() {
    Serial.println("通信開始");
};

// 正常なレスポンスが帰ってきたときのコールバック
request.onSuccess = []() {
    Serial.print("読み取り成功: ");
    Serial.println(readValue);
};

// エラー発生時のコールバック
request.onError = [](std::vector<Modbus::Request::TransactionError> errors) {
    Serial.print("エラー発生: ");
    for (auto error : errors) {
        Serial.print("0x");
        Serial.print(error, HEX);
        Serial.print(" ");
    }
    Serial.println();
};

// 送信したリクエストに関する全ての処理が完了した時（成否問わず）のコールバック
request.onComplete = []() {
    Serial.println("すべての処理を完了");
};

// キャンセル時のコールバック
request.onCanceled = []() {
    Serial.println("リクエストがキャンセルされました");
};

modbus.enqueueRequest(request);
```

> [!NOTE]
>
> - onBegin()が発行されたリクエストでは成功・エラー・レスポンスなしの状態に関わらず、バスの占有状態解除とともに必ず onComplete()が呼ばれます。
> - onSuccess(), onError()はどちらか片方のみ実行されます。
> - ブロードキャスト命令に対しては onSuccess(), onError()は実行されません。

## Request のオプション設定

リクエストの動作を制御するために設定できる追加オプションがあります。

| オプション    | 説明                                                      | デフォルト値 |
| ------------- | --------------------------------------------------------- | ------------ |
| `slaveId`     | 通信対象のスレーブ ID (0-247)                             | 255 (未設定) |
| `replaceable` | 同じ slaveId を持つ新しいリクエストで置き換え可能かどうか | false        |

### slaveId

スレーブ ID は通信相手の Modbus デバイスを識別するために使用します。有効な範囲は 0-247 です。

- `0`: ブロードキャストアドレス（応答なし）
- `1-247`: 個別デバイスアドレス

```cpp
Modbus::WriteRegisterRequest request;
request.slaveId = 5;  // スレーブID 5のデバイスと通信
```

### replaceable

同じスレーブ ID を持つ新しいリクエストで置き換え可能かどうかを制御します。

- `true`: 同じスレーブ ID の新しいリクエストが来た場合、このリクエストはキャンセルされ新しいリクエストに置き換えられます
- `false`: このリクエストは他のリクエストによって置き換えられません(デフォルト)

```cpp
// 重要なリクエストで他のリクエストによる上書きを防止
Modbus::WriteRegisterRequest criticalRequest;
criticalRequest.slaveId = 1;
criticalRequest.writeAddress = 0x0000;
criticalRequest.writeValue = 0xDEAD;
criticalRequest.replaceable = true;  // 上書き防止
modbus.enqueueRequest(criticalRequest);
```

> [!WARNING]
> replaceable フラグが false に指定されたリクエストを短期間に大量にリクエストキューに追加するとリクエストキューがオーバーフローし、`SystemError::REQUEST_QUEUE_OVERFLOW`が発生します。

## リクエストの優先処理

通常、リクエストはキューの末尾に追加され、順番に処理されますが、緊急性の高いリクエストを優先的に処理したい場合は `insertPriorityRequest` メソッドを使用できます。

```cpp
// 緊急性の高いリクエストを最優先で処理
Modbus::WriteRegisterRequest emergencyRequest;
emergencyRequest.slaveId = 1;
emergencyRequest.writeAddress = 0x0000;
emergencyRequest.writeValue = 0x0000;  // 緊急停止値など
modbus.insertPriorityRequest(emergencyRequest);  // 最優先で処理
```

## カスタム診断リクエスト

診断機能（ファンクションコード 8）を使用して、Modbus デバイスの状態診断ができます。

```cpp
Modbus::DiagnosticRequest diagRequest;
diagRequest.slaveId = 1;
diagRequest.subCode = 0;  // Return Query Data
diagRequest.data = 0x1234;  // エコーバックされるテストデータ
diagRequest.onSuccess = []() {
    Serial.println("診断成功");
};
modbus.enqueueRequest(diagRequest);
```

現状、サブコード 0 の`Return Query Data`のみの対応です。

## エラー

このライブラリではエラーをシステムエラー(インスタンスレベルでのエラー)とトランザクションエラー(各リクエスト・レスポンスレベルでのエラー)でレイヤを分けて管理しています。

### システムエラー

`Modbus::SystemError`が発生した場合、`modbus.setErrorCallback([](Modbus::SystemError error){})` に設定したコールバック実行されます。
このコールバックは短期間に大量に呼び出される場合もあることに注意してください。
また、ブロッキングな実装やコールバック内でのインスタンス状態を変更する実装(e.g. modbus.end()とか)は避けてください。

| エラーコード | 説明                                                          |
| ------------ | ------------------------------------------------------------- |
| 0x01         | TOO_MANY_TRANSACTION_ERROR - トランザクションエラーが多すぎる |
| 0x02         | TOO_LONG_YIELD_INTERVAL - yield() 呼び出し周期が 10ms 以上    |
| 0x03         | REQUEST_QUEUE_OVERFLOW - リクエストキューがオーバーフロー     |

それぞれ発生条件と主な原因は以下です

#### 0x01: TOO_MANY_TRANSACTION_ERROR

##### 発生条件

- 連続 3 回以上のトランザクションエラー発生
- 10 秒以内に 2 回目のトランザクションエラー発生

##### 主な原因

- 通信ラインの断線
- バス上に存在しない slaveId へのリクエスト
- 無効な address 領域や無効なデータ値の r/w

#### 0x02: TOO_LONG_YIELD_INTERVAL

##### 発生条件

- yield() 呼び出し周期が 10ms 以上

##### 主な原因

- yield() 呼び出しが周期が 10ms 以下で行えているか確認してください。

#### 0x03: REQUEST_QUEUE_OVERFLOW

##### 発生条件

- リクエストキューがオーバーフロー

##### 主な原因

- キューにリクエストが登録される頻度に対してリクエストの処理が追いついてない。
- replaceable = false (デフォルト挙動)のリクエストが多すぎる。
- yield()呼び出し頻度が少なく、バスを効率的に使えてない。

```cpp
modbus.setErrorCallback([](Modbus::SystemError error) {
    Serial.print("MODBUS ERROR ");
    Serial.println(static_cast<uint8_t>(error), HEX);
});
```

> [!NOTE]
> modbus.yield()呼び出し周期はシステムオーバーヘッドやバスの利用効率の観点から 0.5-5ms の範囲内としてください。
> modbus.yield()呼び出し周期が 10ms を超えるとエラーを出す仕様としてます。

### トランザクションエラー

`Modbus::Request::TransactionError`が発生した場合、`request.onError = [](std::vector<Modbus::Request::TransactionError> errors){}`に設定したコールバック関数が実行されます。
このコールバック内でのブロッキングな実装やコールバック内でのインスタンス状態を変更する実装(e.g. modbus.end()とか)は避けてください。
`Modbus::Request::TransactionError`には Modbus 標準レスポンスエラーコードに加え、独自エラーコードも追加しています。
独自エラーコードはパースできないレスポンス(CRC 不一致)やレスポンスが帰ってこない(タイムアウト)等のエラー検知のために追加しています。

#### Modbus 標準レスポンスエラーコード

| エラーコード | 説明                                                  |
| ------------ | ----------------------------------------------------- |
| 0x01         | ILLEGAL_FUNCTION - 対応していないファンクションコード |
| 0x02         | ILLEGAL_DATA_ADDRESS - 無効なレジスタアドレス         |
| 0x03         | ILLEGAL_DATA_VALUE - 無効なデータ値                   |
| 0x04         | SLAVE_DEVICE_FAILURE - デバイス内部エラー             |
| 0x05         | ACKNOWLEDGE - 処理中（長時間操作）                    |
| 0x06         | SLAVE_DEVICE_BUSY - デバイスビジー                    |
| 0x07         | NEGATIVE_ACKNOWLEDGE - 要求操作不可                   |
| 0x08         | MEMORY_PARITY_ERROR - メモリパリティエラー            |

#### 独自エラーコード

| エラーコード | 説明                                                  |
| ------------ | ----------------------------------------------------- |
| 0xE1         | INVALID_SLAVE_ID - 想定外のスレーブ ID からの応答     |
| 0xE2         | INVALID_FUNCTION - 想定外のファンクションコードの応答 |
| 0xE3         | RESPONSE_TIMEOUT - 応答タイムアウト                   |
| 0xE4         | INVALID_CRC - CRC 不整合                              |
| 0xE5         | INVALID_DATA - データ不整合                           |

```cpp
// エラーハンドリングの例
request.onError = [](std::vector<Modbus::Request::TransactionError> errors) {
    for (auto error : errors) {
        switch (error) {
            case Modbus::Request::TransactionError::RESPONSE_TIMEOUT:
                Serial.println("タイムアウトエラー - デバイスが応答しません");
                // 再試行ロジックなど
                break;
            case Modbus::Request::TransactionError::ILLEGAL_DATA_ADDRESS:
                Serial.println("無効なレジスタアドレスにアクセスしました");
                // アドレス補正ロジックなど
                break;
            case Modbus::Request::TransactionError::INVALID_CRC:
                Serial.println("CRC不整合 - 通信ノイズの可能性があります");
                // 通信速度低下や再試行ロジックなど
                break;
            default:
                Serial.print("その他のエラー: 0x");
                Serial.println(error, HEX);
                break;
        }
    }
};
```

## リクエスト有効性検証

各リクエストタイプには、送信前に内部で検証が行われる `isValid()` メソッドがあります。無効なリクエストは自動的にキャンセルされます。

- 共通の検証ルール:

  - `slaveId` は 0-247 の範囲内
  - リクエスト長とレスポンス長は 256 バイト以下

- リクエストタイプ別の追加検証:
  - `ReadRegisterRequest`: ブロードキャスト不可、少なくとも 1 つの読み取りポインタが必要
  - `DiagnosticRequest`: ブロードキャスト不可、サブコードは 0-21 の範囲内
  - `WriteMultipleRegisterRequest`: 少なくとも 1 つの書き込みデータが必要
  - `ReadWriteMultipleRegisterRequest`: ブロードキャスト不可、少なくとも 1 つの読み取りポインタと書き込みデータが必要

## ステータス遷移図

Modbus クラスの内部状態は、次の状態遷移に従って変化します：

```mermaid
stateDiagram-v2
    [*] --> DISABLED
    DISABLED --> IDLE: begin()
    IDLE --> IDLE: キューが空
    IDLE --> WAITING_RESPONSE: リクエスト送信（通常）
    IDLE --> WAITING_TURNAROUND: リクエスト送信（ブロードキャスト）
    WAITING_RESPONSE --> SILENT_INTERVAL: 応答完了
    WAITING_RESPONSE --> IDLE: タイムアウト
    WAITING_TURNAROUND --> IDLE: ターンアラウンド時間経過
    SILENT_INTERVAL --> IDLE: サイレントインターバル経過
    IDLE --> DISABLED: end()

    note right of DISABLED
        無効状態
    end note

    note right of IDLE
        アイドル状態:
        - リクエストキューを確認
        - 新規リクエストの受付
    end note

    note right of WAITING_RESPONSE
        応答待ち状態:
        - レスポンスバッファにデータ蓄積
        - タイムアウト(1000ms)監視
    end note

    note right of WAITING_TURNAROUND
        ターンアラウンド待ち:
        - ブロードキャスト後の待機時間
        - 200ms (TURNAROUND_MS)
    end note

    note right of SILENT_INTERVAL
        サイレントインターバル:
        - 次のコマンド送信前の待機
        - 2.5ms (SILENT_INTERVAL_US)
    end note
```

## 通信シーケンス

```mermaid
sequenceDiagram
    participant App as アプリケーション
    participant Lib as Modbusライブラリ
    participant Device as Modbusデバイス

    App->>Lib: begin(baud, config)
    Note over Lib: DISABLED→IDLE

    App->>Lib: enqueueRequest(request)
    Note over Lib: リクエストをコピーしてキューに追加

    loop 定期実行
        App->>Lib: yield()

        alt ステータス: IDLE かつ キューにリクエストあり
            Lib->>Lib: onBegin() コールバック実行
            Lib->>Device: リクエスト送信
            Note over Lib: IDLE→WAITING_RESPONSE
        end

        alt ステータス: WAITING_RESPONSE
            Device-->>Lib: レスポンス受信
            alt レスポンス完了
                Lib->>Lib: processResponse()
                alt 正常応答
                    Lib->>Lib: storeReadValues()
                    Lib->>Lib: onSuccess() コールバック実行
                else エラー応答
                    Lib->>Lib: onError() コールバック実行
                end
                Lib->>Lib: onComplete() コールバック実行
                Note over Lib: WAITING_RESPONSE→SILENT_INTERVAL
            else タイムアウト
                Lib->>Lib: processTimeout()
                Lib->>Lib: onError() コールバック実行
                Lib->>Lib: onComplete() コールバック実行
                Note over Lib: WAITING_RESPONSE→IDLE
            end
        end

        alt ステータス: SILENT_INTERVAL
            Note over Lib: サイレントインターバル経過で
            Note over Lib: SILENT_INTERVAL→IDLE
        end
    end

    App->>Lib: end()
    Note over Lib: IDLE→DISABLED
```

## デバッグ

通信の状態を確認するには、`printStatus()`メソッドを使用します：

```cpp
// 現在の状態、キューの長さ、レスポンスバッファのサイズを表示
modbus.printStatus();
```

## バージョン更新ガイド

このライブラリでは、GitHub のタグ機能を使用して自動的にバージョン番号を管理しています。

### バージョン番号の考え方

このリポジトリでのバージョン情報はセマンティックバージョニングによって管理します。
形式は`<major>.<minor>.<patch>`で、以下にそれぞれのインクリメントタイミングを示します。

| セグメント | 更新タイミング                       |
| ---------- | ------------------------------------ |
| major      | 後方互換性がない場合                 |
| minor      | 後方互換性があり機能性を追加した場合 |
| patch      | 後方互換性を伴うバグ修正             |

### 新しいバージョンのリリース方法

1. 新しいタグを作成します：

   ```bash
   git tag -a v1.0.1 -m "Release version 1.0.1"
   ```

2. タグを GitHub にプッシュします：

   ```bash
   git push origin v1.0.1
   ```

3. GitHub Actions が自動的に`library.properties`ファイルのバージョン番号を更新します。

### 注意事項

- バージョン更新の後、GitHub Actions が`library.properties`ファイルを更新し、自動的にコミットを作成します。
- この変更を取得するには、リポジトリをプルする必要があります：`git pull origin main`

## 既知の問題点

### 受信バッファオーバーフローリスク

Teensy4.1 のシリアルの受信バッファはデフォルトで 64byte しかないので、230400bps の 8E1 で使う場合、yield() 呼び出し周期が 3ms 以上だと受信バッファがオーバーフローする可能性があります。

```math
\frac{1}{230400} \text{s/bit} \times 11 \text{bit} \times 64 \text{byte} = 3.06 \text{ms}
```

- Read 時の最大読み取りレジスタ数は 29 レジスタ程度に抑えることを推奨します

## Teensy4.1 のハードウェアシリアルのデフォルトバッファ容量

- 送信バッファ: 40 バイト
- 受信バッファ: 64 バイト

## TODO

- 優先順位決定を数で行ったほうがいいかも
- 作成されたリクエストに対してタイムアウトあってもいいかも
- readme に yield 呼び出し周期による rx バッファオーバーフローリスク記述する(特に 2ms 呼び出しの場合)
- ↑ シリアルバッファ static 宣言でクラス内に配置した状態で拡大できるっぽいぞ 👀
- 初期化子リストみなおし。インスタンス作成時に渡すパラメータのみ初期化子りすとにして、それ以外の初期パラメータ(実行中変更されうる変数)はコンストラクタに書くとかどうかな
- lowWord, lowByte そのあたりの実装見直し
- static 調査
- サイレントインターバル・ターンアラウンドその他時間はボーレートによって変えなくていいか調査
