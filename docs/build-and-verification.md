# ビルドと検証の記録

## 前提確認（実測）
- ESP32-S3 SuperMini ×6台を esptool で実測：全台が ESP32-S3 (QFN56) rev v0.2 /
  Embedded Flash 4MB (XMC) / Embedded PSRAM 2MB (AP_3v3) で逐語一致。PSRAMなし個体の混入なし。

## ビルド（VM、ESP-IDF v6.0.3、トークンなし）
- `check_sizes`: `muse-gadget.bin` 0x161000 bytes、factory 0x3E0000 に対し **0x27F000 (64%) free**
  （判定基準「空き10%以上」を厳密判定で PASS）
- オーバーレイの全 CONFIG 行が生成 sdkconfig へ到達（19/19）
- パーティション生成結果: nvs 0x11000/0x6000、phy_init 0x17000/0x1000、factory 0x20000/0x3E0000（OTAなし）
- 独立レビュー（設計13判断との全量対比）: 全項目一致
- ファームウェア `muse-gadget.bin`: 1,445,888 bytes、md5 `1e481ebd769f7b493af148094fa361e7`、
  sha256 `87bcd42bf127513645a3e91fec54878b9ca610302901af0d7f1bea9a4fcb7db4`

## 実機検証（1台目、2026-12-05）
- 書き込み: 4ファイル全て `Hash of data verified.`
- 起動ログ（逐語抜粋）:
  - `link.main: Muse Gadget starting`
  - `link.led: LED status ready: addressable RGB (GPIO=48)`
  - `esp_psram: Found 2MB PSRAM device` / `Speed: 80MHz`
  - `spi_flash: flash io: dio`
  - `link.button: button ready (GPIO 0: ...)`
  - 版数 `1.0.0+g7e79a38c.dirty` がビルド記録と一致
- LED: アンテナ側の WS2812 が橙色に呼吸（advertising 状態、コード上 breathe 2000ms）。
  色の一致で GPIO48 と GRB 順序を実機確定
- BLE: `MuseGadget-XXXXXX` として advertising を確認
- ペアリング: トークン受理（バナー表示 `48 chars, sha256 …`）→ アプリでボタン確認 →
  Wi-Fi 接続 → LED 青→緑 → heartbeat が `setup=done wifi=up ws=up raw=up` で安定
- Muse 側の登録情報でも model_id / model_name / version が設計どおりであることを確認

## ble.* 有効化（light2-ble1、2台目、2026-12-05）
- 変更はオーバーレイ末尾の3行のみ（Cコード変更なし）:
  `CONFIG_HOMEHUB_BLE_PERSISTENT=y`、`CONFIG_HOMEHUB_BLE_COMMANDS=y`、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=3`
- ビルド: アプリ 1,511,424 bytes（0x171000）、空き 62.8%。独立レビューで全項目一致
  （到達照合、light1 からの不変条件、トークン非混入、パーティション表はバイト単位で同一）
- ファームウェア `muse-gadget.bin` md5 `0e7b38d8b73b456a9e3051787eb92ebc`、
  sha256 `b3c5e119b4c8d32bd75d4fbc9009d5fa73691b50655fe639e7cf6a551b6240b9`
- 実機検証: 書き込み・起動・ペアリング完了。heartbeat が `setup=done wifi=up ws=up raw=up ble=companion`
  で安定（light1 は `ble=off`）。接続時の内部RAMは int=96K / min=73K（light1 は 134K / 124K）
- Muse 側で登録コマンド14件（標準4＋ble.* 10件）を確認し、ble.state と ble.scan を実実行
  （ble.scan は8秒で5件検出、名前つきデバイスの同定を含む）

## 既知の観察事項
- ペアリング遷移中に BLE 停止処理（nimble_host / ble_stop）で1回パニックし自動復帰（1台目）。
  認証情報は NVS に保存済みで再接続により完結。その後の連続稼働で再発なし。
  BLE常駐版（2台目）では同経路を通らず発生しなかった。
- 2台目で、Muse 側の初回 ble.state 呼び出し前後に原因未特定の再起動が1回（外的要因なし）。
  2回目以降の呼び出しは正常で、その後安定稼働。要監視。
- `esp_ota_ops: not found otadata` は単一アプリ構成では想定どおり（無害）。
