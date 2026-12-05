# SDK modifications — ESP32-S3 SuperMini port

ベース: `facebookincubator/muse-gadget-sdk` @ `7e79a38c6d8a0444b112fddb7847396bccc06e96`
（このコミットに対してのみ適用を検証済み）

## 内容

| ファイル | 種別 | 内容 |
|---|---|---|
| `esp32/devices/sdkconfig.esp32-s3-supermini` | 新規 | SuperMini用オーバーレイ（LED GPIO48、ボタンGPIO0、Flash 4MB DIO、PSRAM QUAD、CYD用4MB単一アプリテーブル流用、独自 model_id/name、BLE常駐＋ble.* 有効化） |
| `supermini-port.patch` | 変更 | `esp32/tools/board.sh`（ボード登録＋usage行範囲の拡張）、`esp32/devices/README.md`、`esp32/README.md`、`esp32/AGENTS.md`（各1〜2行の追加） |

注: `devices/README.md` の Features マトリクス列は未追加（意図的な保留。機能に影響なし）。

## 適用手順

SDK を上記コミットでクローンした状態で:

```sh
# SDK ルートで
cp /path/to/this/dir/esp32/devices/sdkconfig.esp32-s3-supermini esp32/devices/
git apply /path/to/this/dir/supermini-port.patch
```

## ビルドと書き込み

```sh
cd esp32
tools/board.sh esp32-s3-supermini build   # トークンなしでビルドされる
```

生成物（bootloader / partition-table / phy_init_data / muse-gadget）を
esptool で 0x0 / 0x10000 / 0x17000 / 0x20000 へ書き込む
（`--flash-mode dio --flash-freq 80m --flash-size 4MB`）。

トークンはビルドに含めず、起動後にシリアルコンソールから
`>sdk_token=…` で投入する。ペアリングは Muse アプリの
Settings > Devices > Developer mode → Add Device から行い、
指示が出たら基板の BOOT ボタンを押す。
