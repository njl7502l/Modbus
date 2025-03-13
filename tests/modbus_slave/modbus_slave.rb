#!/usr/bin/env ruby
require "bundler/setup"
Bundler.require

class ModbusSlave
  FUNCTION_READ_HOLDING_REGISTERS = 0x03
  FUNCTION_WRITE_SINGLE_REGISTER = 0x06
  FUNCTION_DIAGNOSTICS = 0x08
  FUNCTION_WRITE_MULTIPLE_REGISTERS = 0x10
  FUNCTION_READ_WRITE_MULTIPLE_REGISTERS = 0x17
  
  def initialize(port_name, baud_rate = 9600, data_bits = 8, parity = :none, stop_bits = 1, slave_id = 1)
    @logger = Logger.new(STDOUT)
    @logger.level = Logger::INFO
    @logger.formatter = proc do |severity, datetime, progname, msg|
      "#{datetime.strftime('%H:%M:%S.%L')} > [#{severity}] #{msg}\n"
    end
    
    @logger.info("Initializing MODBUS slave on port #{port_name}")
    @slave_id = slave_id
    @buffer = []
    @baud_rate = baud_rate
    
    # メモリマップの初期化 (サンプルデータで初期化)
    @holding_registers = Array.new(10000, 0)
    # テスト用データの設定
    (0..20).each { |i| @holding_registers[i] = i * 100 }
    @holding_registers[0x1200] = 0
    @holding_registers[0x1201] = 1
    @holding_registers[0x1202] = 0
    @holding_registers[0x1203] = 5
    @holding_registers[0x1204] = 0
    @holding_registers[0x1205] = 3

    @holding_registers[0x1220] = 0
    @holding_registers[0x1221] = 1
    @holding_registers[0x1222] = 0
    @holding_registers[0x1223] = 5
    @holding_registers[0x1224] = 0
    @holding_registers[0x1225] = 133

    @holding_registers[0x028E] = 0
    @holding_registers[0x007F] = 0b100

    begin
      # シリアルポートの設定
      @serial = Serial.new(port_name, baud_rate, data_bits, parity, stop_bits)
      @logger.info("Serial port opened successfully")
    rescue => e
      @logger.error("Failed to open serial port: #{e.message}")
      raise e
    end
  end
  
  # メインループ
  def run
    @logger.info("MODBUS slave started. Press Ctrl+C to exit.")
    @running = true
    
    while @running do
      begin
        # バイトごとに読み込み、バッファに追加
        if byte = @serial.getbyte
          @buffer << byte
          
          # バッファのダンプ
          if @buffer.size >= 8 && @buffer.size <= 20
            @logger.debug("Buffer: #{format_hex(@buffer)}")
          end
          
          # 完全なフレームの検出と処理
          find_and_process_frames
        end
        
        # CPU使用率を下げるための小さな遅延
        sleep(0.001)
      rescue Interrupt
        @logger.info("Interrupted by user")
        @running = false
      rescue => e
        @logger.error("Error: #{e.message}")
        @logger.debug(e.backtrace.join("\n"))
        sleep(0.1)
      end
    end
    
    @serial.close
    @logger.info("MODBUS slave stopped")
  end
  
  private
  
  # フレーム検出と処理
  def find_and_process_frames
    # バッファが小さすぎる場合は処理しない
    return if @buffer.size < 8
    
    # バッファの先頭から1バイトずつスキャンして有効なフレームを探す
    scan_idx = 0
    while scan_idx < @buffer.size
      potential_frame_start = scan_idx
      
      # フレームの先頭として有効か（スレーブIDとファンクションコードをチェック）
      slave_id = @buffer[potential_frame_start]
      if slave_id != @slave_id && slave_id != 0
        scan_idx += 1
        next
      end
      
      # 現在位置でフレームを抽出できるか確認
      function_code = @buffer[potential_frame_start + 1]
      frame = nil
      frame_length = 0
      
      case function_code
      when FUNCTION_READ_HOLDING_REGISTERS, FUNCTION_WRITE_SINGLE_REGISTER, FUNCTION_DIAGNOSTICS
        # 固定長フレーム (8バイト)
        if potential_frame_start + 8 <= @buffer.size
          frame = @buffer[potential_frame_start...(potential_frame_start + 8)]
          frame_length = 8
        end
      when FUNCTION_WRITE_MULTIPLE_REGISTERS
        # 可変長フレーム
        if potential_frame_start + 7 <= @buffer.size
          byte_count = @buffer[potential_frame_start + 6]
          expected_length = 9 + byte_count
          
          # データバイト数の妥当性チェック
          if byte_count <= 246 && (potential_frame_start + expected_length) <= @buffer.size
            # CRCチェック前に受信データのフォーマット確認
            @logger.debug("Write Multiple frame detected: #{format_hex(@buffer[potential_frame_start...(potential_frame_start + expected_length)])}")
            @logger.debug("Byte count: #{byte_count}, Expected total length: #{expected_length}")
            
            frame = @buffer[potential_frame_start...(potential_frame_start + expected_length)]
            frame_length = expected_length
          end
        end
      when FUNCTION_READ_WRITE_MULTIPLE_REGISTERS
        # 可変長フレーム
        if potential_frame_start + 11 <= @buffer.size
          byte_count = @buffer[potential_frame_start + 10]
          expected_length = 13 + byte_count
          
          # データバイト数の妥当性チェック
          if byte_count <= 242 && (potential_frame_start + expected_length) <= @buffer.size
            # CRCチェック前に受信データのフォーマット確認
            @logger.debug("Read/Write Multiple frame detected: #{format_hex(@buffer[potential_frame_start...(potential_frame_start + expected_length)])}")
            
            frame = @buffer[potential_frame_start...(potential_frame_start + expected_length)]
            frame_length = expected_length
          end
        end
      end
      
      # フレームが見つかった場合は処理
      if frame && frame_length > 0
        @logger.debug("Processing potential frame: #{format_hex(frame)}")
        
        # CRCの検証
        calculated_crc = calculate_crc(frame[0...-2])
        received_crc = (frame[-1] << 8) | frame[-2]
        
        if calculated_crc == received_crc
          @logger.debug("Valid CRC: calculated=0x#{calculated_crc.to_s(16)}, received=0x#{received_crc.to_s(16)}")
          
          # フレームを処理
          process_request(frame)
          
          # 処理済みのフレームをバッファから削除
          @buffer.slice!(potential_frame_start, frame_length)
          
          # インデックスをリセット（新しいバッファの先頭から再検索）
          scan_idx = 0
        else
          @logger.debug("Invalid CRC: calculated=0x#{calculated_crc.to_s(16)}, received=0x#{received_crc.to_s(16)}")
          
          # 特に Write Multiple (0x10) のCRCエラーを詳細にログ
          if function_code == FUNCTION_WRITE_MULTIPLE_REGISTERS
            register_count = (frame[4] << 8) | frame[5]
            bytes_expected = register_count * 2
            byte_count = frame[6]
            
            @logger.debug("Write Multiple details - Register count: #{register_count}, Bytes expected: #{bytes_expected}, Byte count: #{byte_count}")
            
            # Write Multipleリクエストを詳細解析
            raw_data = "Raw bytes: "
            frame.each_with_index do |b, i|
              raw_data += sprintf("[%d]=%02X ", i, b)
            end
            @logger.debug(raw_data)
          end
          
          # CRCが不正な場合は1バイト進めて再検索
          scan_idx += 1
        end
      else
        # フレームが見つからなかった場合は次の位置へ
        scan_idx += 1
      end
    end
    
    # バッファが大きくなりすぎないようにする
    if @buffer.size > 256
      @logger.warn("Buffer overflow, clearing buffer (size: #{@buffer.size})")
      @buffer = []
    end
  end
  
  # バイト配列を16進数文字列に変換
  def format_hex(bytes)
    bytes.map { |b| sprintf('%02X', b) }.join(' ')
  end
  
  # MODBUSのCRC16計算
  def calculate_crc(data)
    crc = 0xFFFF
    
    data.each do |byte|
      crc ^= byte
      8.times do
        if (crc & 0x0001) != 0
          crc = (crc >> 1) ^ 0xA001
        else
          crc = crc >> 1
        end
      end
    end
    
    crc
  end
  
  # リクエストの処理
  def process_request(request)
    slave_id = request[0]
    function_code = request[1]
    
    @logger.info("Processing request - Slave ID: #{slave_id}, Function: 0x#{function_code.to_s(16)}")
    
    # ブロードキャストの場合はレスポンスを返さない
    is_broadcast = (slave_id == 0)
    
    # ファンクションコードに応じた処理
    case function_code
    when FUNCTION_READ_HOLDING_REGISTERS
      handle_read_holding_registers(request) unless is_broadcast
    when FUNCTION_WRITE_SINGLE_REGISTER
      handle_write_single_register(request, is_broadcast)
    when FUNCTION_DIAGNOSTICS
      handle_diagnostics(request) unless is_broadcast
    when FUNCTION_WRITE_MULTIPLE_REGISTERS
      handle_write_multiple_registers(request, is_broadcast)
    when FUNCTION_READ_WRITE_MULTIPLE_REGISTERS
      handle_read_write_multiple_registers(request) unless is_broadcast
    else
      # サポートされていないファンクションコードの場合
      send_exception_response(function_code, 0x01) unless is_broadcast  # 不正なファンクション
    end
  end
  
  # 03h: 保持レジスタ読み取り
  def handle_read_holding_registers(request)
    start_address = (request[2] << 8) | request[3]
    register_count = (request[4] << 8) | request[5]
    
    @logger.info("Read Holding Registers - Start: #{start_address.to_s(16)}, Count: #{register_count}")
    
    # エラーチェック
    if register_count < 1 || register_count > 125 || (start_address + register_count) > @holding_registers.size
      return send_exception_response(FUNCTION_READ_HOLDING_REGISTERS, 0x02)  # 不正なアドレス
    end
    
    # レスポンスの構築
    response = [@slave_id, FUNCTION_READ_HOLDING_REGISTERS, register_count * 2]
    
    register_count.times do |i|
      register_value = @holding_registers[start_address + i]
      response << ((register_value >> 8) & 0xFF)  # 上位バイト
      response << (register_value & 0xFF)        # 下位バイト
    end
    
    send_response(response)
  end
  
  # 06h: 単一レジスタ書き込み
  def handle_write_single_register(request, is_broadcast)
    register_address = (request[2] << 8) | request[3]
    register_value = (request[4] << 8) | request[5]
    
    @logger.info("Write Single Register - Address: #{register_address.to_s(16)}, Value: #{register_value}")
    
    # エラーチェック
    if register_address >= @holding_registers.size
      return send_exception_response(FUNCTION_WRITE_SINGLE_REGISTER, 0x02) unless is_broadcast  # 不正なアドレス
    end
    
    # レジスタ値の更新
    @holding_registers[register_address] = register_value
    
    # ブロードキャストでなければレスポンスを返す
    unless is_broadcast
      # リクエストをそのままレスポンスとして返す
      response = request[0..-3].dup
      send_response(response)
    end
  end
  
  # 08h: 診断
  def handle_diagnostics(request)
    sub_function = (request[2] << 8) | request[3]
    data = (request[4] << 8) | request[5]
    
    @logger.info("Diagnostics - Sub-function: #{sub_function}, Data: #{data}")
    
    # サブファンクション 0 (Return Query Data) のみサポート
    if sub_function != 0
      return send_exception_response(FUNCTION_DIAGNOSTICS, 0x01)  # 不正なファンクション
    end
    
    # リクエストをそのままレスポンスとして返す
    response = request[0..-3].dup
    send_response(response)
  end
  
  # 10h: 複数レジスタ書き込み
  def handle_write_multiple_registers(request, is_broadcast)
    start_address = (request[2] << 8) | request[3]
    register_count = (request[4] << 8) | request[5]
    byte_count = request[6]
    
    @logger.info("Write Multiple Registers - Start: #{start_address.to_s(16)}, Count: #{register_count}, Bytes: #{byte_count}")
    
    # 詳細なデバッグ出力
    debug_info = "Write Multiple details: "
    request.each_with_index do |b, i|
      debug_info += sprintf("[%d]=%02X ", i, b)
    end
    @logger.debug(debug_info)
    
    # エラーチェック
    if register_count < 1 || register_count > 123 || byte_count != register_count * 2 || 
       (start_address + register_count) > @holding_registers.size
      return send_exception_response(FUNCTION_WRITE_MULTIPLE_REGISTERS, 0x02) unless is_broadcast  # 不正なアドレス
    end
    
    # レジスタ値の更新
    register_count.times do |i|
      value = (request[7 + i * 2] << 8) | request[8 + i * 2]
      @holding_registers[start_address + i] = value
      @logger.debug("Set register[#{start_address + i}] = #{value}")
    end
    
    # ブロードキャストでなければレスポンスを返す
    unless is_broadcast
      # レスポンスの構築
      response = [
        @slave_id,
        FUNCTION_WRITE_MULTIPLE_REGISTERS,
        (start_address >> 8) & 0xFF,
        start_address & 0xFF,
        (register_count >> 8) & 0xFF,
        register_count & 0xFF
      ]
      
      # レスポンスのCRC計算前に詳細表示
      @logger.debug("Write Multiple response (pre-CRC): #{format_hex(response)}")
      send_response(response)
    end
  end
  
  # 17h: 複数レジスタ読み書き
  def handle_read_write_multiple_registers(request)
    read_start_address = (request[2] << 8) | request[3]
    read_register_count = (request[4] << 8) | request[5]
    write_start_address = (request[6] << 8) | request[7]
    write_register_count = (request[8] << 8) | request[9]
    write_byte_count = request[10]
    
    @logger.info("Read/Write Multiple Registers - Read Start: #{read_start_address.to_s(16)}, Read Count: #{read_register_count}, " +
                 "Write Start: #{write_start_address.to_s(16)}, Write Count: #{write_register_count}, Write Bytes: #{write_byte_count}")
    
    # 詳細なデバッグ出力
    debug_info = "Read/Write Multiple details: "
    request.each_with_index do |b, i|
      debug_info += sprintf("[%d]=%02X ", i, b)
    end
    @logger.debug(debug_info)
    
    # エラーチェック
    if read_register_count < 1 || read_register_count > 125 || 
       write_register_count < 1 || write_register_count > 121 || 
       write_byte_count != write_register_count * 2 || 
       (read_start_address + read_register_count) > @holding_registers.size ||
       (write_start_address + write_register_count) > @holding_registers.size
      return send_exception_response(FUNCTION_READ_WRITE_MULTIPLE_REGISTERS, 0x02)  # 不正なアドレス
    end
    
    # 書き込み処理
    write_register_count.times do |i|
      value = (request[11 + i * 2] << 8) | request[12 + i * 2]
      @holding_registers[write_start_address + i] = value
      @logger.debug("Set register[#{write_start_address + i}] = #{value}")
    end
    
    # 読み取りレスポンスの構築
    response = [@slave_id, FUNCTION_READ_WRITE_MULTIPLE_REGISTERS, read_register_count * 2]
    
    read_register_count.times do |i|
      register_value = @holding_registers[read_start_address + i]
      response << ((register_value >> 8) & 0xFF)  # 上位バイト
      response << (register_value & 0xFF)        # 下位バイト
    end
    
    # レスポンスのCRC計算前に詳細表示
    @logger.debug("Read/Write Multiple response (pre-CRC): #{format_hex(response)}")
    send_response(response)
  end
  
  # 例外レスポンスの送信
  def send_exception_response(function_code, exception_code)
    response = [
      @slave_id,
      function_code | 0x80,  # エラー応答のため最上位ビットをセット
      exception_code
    ]
    
    send_response(response)
  end
  
  # レスポンスの送信
  def send_response(response)
    # CRCの追加
    crc = calculate_crc(response)
    response << (crc & 0xFF)         # 下位バイト
    response << ((crc >> 8) & 0xFF)  # 上位バイト
    
    # CRC付きレスポンスの詳細表示
    @logger.debug("Sending response with CRC: #{format_hex(response)}")
    
    # レスポンス送信前に少し遅延（コンテキストスイッチ用、タイミングには依存しない）
    sleep(0.01)
    
    # バイト単位で送信（より確実にするため）
    response.each do |byte|
      @serial.write(byte.chr)
    end
    
    # 送信後に少し遅延（コンテキストスイッチ用、タイミングには依存しない）
    sleep(0.01)
  end
end

# メイン処理
if __FILE__ == $0
  # コマンドライン引数の解析
  port = ARGV[0] || "/dev/tty.usbserial-XXXXXXXX"  # デフォルトのシリアルポート名、環境に合わせて変更
  baud_rate = (ARGV[1] || 9600).to_i
  slave_id = (ARGV[2] || 1).to_i
  
  puts "MODBUS Slave Simulator (Final Version)"
  puts "---------------------"
  puts "Port: #{port}"
  puts "Baud Rate: #{baud_rate}"
  puts "Slave ID: #{slave_id}"
  puts "Supported Functions: 03h (Read), 06h (Write Single), 08h (Diagnostics), 10h (Write Multiple), 17h (Read/Write)"
  puts "Press Ctrl+C to exit"
  puts "---------------------"
  
  begin
    slave = ModbusSlave.new(port, baud_rate, 8, :even, 1, slave_id)
    slave.run
  rescue => e
    puts "Error: #{e.message}"
    exit 1
  end
end
