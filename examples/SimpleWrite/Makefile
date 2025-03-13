PROJECT_NAME = SimpleWrite
BOARD = teensy:avr:teensy41  # 使用するTeensyボード

SKETCH_PATH = $(PROJECT_NAME).ino
LIB_ROOT = ../..             # ライブラリのルートディレクトリ（相対パス）

ARDUINO_CLI = arduino-cli
BUILD_FLAGS = --build-property "build.usbtype=USB_SERIAL" --build-property "build.fcpu=600000000"

# ターゲット定義
.PHONY: all build upload clean list verify

all: build

build:
	@echo "ビルド中: $(PROJECT_NAME) ($(BOARD))"
	$(ARDUINO_CLI) compile --fqbn $(BOARD) $(BUILD_FLAGS) --library $(LIB_ROOT) $(SKETCH_PATH)

verify:
	@echo "検証中: $(PROJECT_NAME) ($(BOARD))"
	$(ARDUINO_CLI) compile --fqbn $(BOARD) $(BUILD_FLAGS) --library $(LIB_ROOT) --verify $(SKETCH_PATH)

upload:
	@if [ -z "$(PORT)" ]; then \
		echo "エラー: PORTが指定されていません"; \
		echo "使用例: make upload PORT=usb:XXXXXXX"; \
		exit 1; \
	fi
	@echo "アップロード中: ポート $(PORT)"
	$(ARDUINO_CLI) upload --fqbn $(BOARD) --port $(PORT) $(SKETCH_PATH)

monitor:
	@if [ -z "$(PORT)" ]; then \
		echo "エラー: PORTが指定されていません"; \
		echo "使用例: make monitor PORT=usb:XXXXXXX"; \
		exit 1; \
	fi
	@echo "シリアルモニターを開始: ポート $(PORT)"
	$(ARDUINO_CLI) monitor --port $(PORT)

clean:
	@echo "ビルドファイルを削除中..."
	rm -rf build/

list:
	@echo "利用可能なボード:"
	$(ARDUINO_CLI) board list

help:
	@echo "使用方法:"
	@echo "  make build                   # ビルドのみ実行"
	@echo "  make verify                  # 検証のみ実行（アップロードなし）" 
	@echo "  make upload PORT=usb:XXXXXXX # 指定したUSBデバイスにアップロード"
	@echo "  make monitor PORT=usb:XXXXXXX # シリアルモニターを開始"
	@echo "  make clean                   # ビルドファイルを削除"
	@echo "  make list                    # 接続されているボードを表示"
