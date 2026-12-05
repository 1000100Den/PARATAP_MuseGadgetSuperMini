# PARATAP_MuseGadgetSuperMini

ESP32-S3 SuperMini（ESP32-S3FH4R2: Flash 4MB / PSRAM 2MB）を、Meta公式 Muse Gadgets SDK の
ヘッドレス（Light）ガジェットとして動かすための移植プロジェクト。

## 状態

**Light移植は完了し、実機で稼働中**（2026-12-05）。

- 対象ボード: ESP32-S3 SuperMini ×6台を実測し、全台が Flash 4MB / PSRAM 2MB であることを確認
- ビルド: アプリ 0x161000 bytes / factory パーティション 0x3E0000 に対し **64% free**（check_sizes）
- 実機検証: 書き込み・起動・PSRAM認識・BLE advertising・LED（GPIO48 WS2812）・ボタンを確認
- ペアリング完了: Muse にガジェットとして登録されオンライン稼働中
  - model_id: `paratap-esp32-s3-supermini`
  - model_name: `PARATAP ESP32-S3 SuperMini`
  - firmware version: `1.0.0+g7e79a38c.dirty`（SDK @ 7e79a38 + 本移植）

## 移植内容

ベースSDK: `facebookincubator/muse-gadget-sdk` @ `7e79a38c6d8a0444b112fddb7847396bccc06e96`

変更は `sdk-modifications/` に分離して収録（SDK本体は含まない）:

- 新規オーバーレイ `esp32/devices/sdkconfig.esp32-s3-supermini`
  - LED: GPIO48（基板WS2812）、ボタン: GPIO0（BOOT）
  - Flash 4MB / DIO、PSRAM QUAD 明示
  - パーティションは出荷済み `partitions_cyd_4mb.csv`（単一アプリ、OTAなし）を流用
- 既存ファイルへの変更はパッチ形式（`sdk-modifications/supermini-port.patch`）:
  `tools/board.sh` へのボード登録と、README/AGENTS への行追加のみ

適用と再現手順は [sdk-modifications/README.md](sdk-modifications/README.md)、
設計判断は [docs/port-design-v1.md](docs/port-design-v1.md)、
ビルドと検証の記録は [docs/build-and-verification.md](docs/build-and-verification.md) を参照。

## 既知の観察事項

- ペアリング遷移中に BLE 停止処理で1回パニックが発生し自動復帰した事例あり（認証情報は保持され再接続で完結、再発なし）。
- 単一アプリ構成のため otadata が無く、`esp_ota_mark_app_valid_cancel_rollback failed` が起動時に出るが無害。

## 範囲外（将来候補）

- ブザー／照度センサ（GL5528）の `link.register` カスタムコマンド拡張
- 音声（マイク／スピーカ）と GC9A01 フルUI — Flash 4MB の公式経路では不可
