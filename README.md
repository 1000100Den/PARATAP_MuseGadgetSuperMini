# PARATAP_MuseGadgetSuperMini

ESP32-S3 SuperMini（ESP32-S3FH4R2: Flash 4MB / PSRAM 2MB）を、Meta公式 Muse Gadgets SDK の
ヘッドレス（Light）ガジェットとして動かすための移植プロジェクト。

## 状態

**Light移植は完了し、実機で稼働中**（2026-12-05）。**ble.\*（近傍BLEスキャン・通信）の有効化**に続き、
内蔵アンテナのみを使う **radio拡張（light3-radio1）** を実装し、検証用個体で約6.4日の連続観察に合格したうえで
常駐ノードへも展開済み（2026-12-18）。2台が稼働している。

- 対象ボード: ESP32-S3 SuperMini ×6台を実測し、全台が Flash 4MB / PSRAM 2MB であることを確認
- ビルド: light1 はアプリ 0x161000 bytes / factory 0x3E0000 に対し **64% free**、
  ble.\* 有効化版（light2-ble1）は 0x171000 bytes で **62.8% free**（check_sizes）
- 実機検証: 書き込み・起動・PSRAM認識・BLE advertising・LED（GPIO48 WS2812）・ボタンを確認
- ペアリング完了: Muse にガジェットとして登録されオンライン稼働中
  - model_id: `paratap-esp32-s3-supermini`
  - model_name: `PARATAP ESP32-S3 SuperMini`
  - firmware version: `1.0.0+g7e79a38c.dirty`（SDK @ 7e79a38 + 本移植）
- 運用構成: 1台目＝機能拡張検証用（light3-radio1、BLE集計を常時稼働）、
  2台目＝常駐ノード（light3-radio1 最小構成＝集計は明示開始、Wi-Fi AP 付近に設置。
  安定性調査と LED 表示に関する既知の問題は `docs/build-and-verification.md` を参照）
- radio拡張: `radio.wifi_scan`（接続中のBSSID単位APスキャン）、`radio.rssi`（自局RSSI時系列）、
  `radio.ble_presence`（低デューティ連続スキャン＋集計、iBeacon/Eddystone解析）の3コマンドを追加し、
  登録コマンドは17件。詳細は `docs/build-and-verification.md`
- ble.\* の実証: 登録コマンドに ble.state／scan／connect／read／write／subscribe 等10件が出現し、
  ble.scan で近傍デバイスの検出を確認。BLE常駐の内部RAMコストは実測で約38〜51K
  （接続時 min 73K、light1 の 124K と対比）

## 移植内容

ベースSDK: `facebookincubator/muse-gadget-sdk` @ `7e79a38c6d8a0444b112fddb7847396bccc06e96`

変更は `sdk-modifications/` に分離して収録（SDK本体は含まない）:

- 新規オーバーレイ `esp32/devices/sdkconfig.esp32-s3-supermini`
  - LED: GPIO48（基板WS2812）、ボタン: GPIO0（BOOT）
  - Flash 4MB / DIO、PSRAM QUAD 明示
  - パーティションは出荷済み `partitions_cyd_4mb.csv`（単一アプリ、OTAなし）を流用
- radio拡張の新規モジュール `esp32/main/radio_ext.c/.h`（`CONFIG_PARATAP_RADIO_EXT` で有効化）
- 既存ファイルへの変更はパッチ形式（`sdk-modifications/supermini-port.patch`）:
  `tools/board.sh` へのボード登録、README/AGENTS への行追加、radio拡張のフック
  （app.c／noise_control.cpp／ble_commands.c／wifi_mgr.c/.h／CMakeLists.txt／Kconfig.projbuild）

適用と再現手順は [sdk-modifications/README.md](sdk-modifications/README.md)、
設計判断は [docs/port-design-v1.md](docs/port-design-v1.md)、
ビルドと検証の記録は [docs/build-and-verification.md](docs/build-and-verification.md) を参照。

## 既知の観察事項

- ペアリング遷移中に BLE 停止処理で1回パニックが発生し自動復帰した事例あり（認証情報は保持され再接続で完結、再発なし）。
- 単一アプリ構成のため otadata が無く、`esp_ota_mark_app_valid_cancel_rollback failed` が起動時に出るが無害。

## 範囲外（将来候補）

- ブザー／照度センサ（GL5528）の `link.register` カスタムコマンド拡張
- 音声（マイク／スピーカ）と GC9A01 フルUI — Flash 4MB の公式経路では不可
